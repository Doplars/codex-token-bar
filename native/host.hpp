#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <appmodel.h>
#include <string>
#include <uiautomation.h>
#include <vector>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
inline bool officialWindow(HWND w, bool requireTitle = true) {
  if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER))
    return false;
  wchar_t cls[80]{};
  GetClassNameW(w, cls, 80);
  if (wcscmp(cls, L"Chrome_WidgetWin_1") ||
      (requireTitle && !GetWindowTextLengthW(w)))
    return false;
  DWORD pid{};
  GetWindowThreadProcessId(w, &pid);
  HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!p)
    return false;
  wchar_t family[256]{};
  UINT32 length = 256;
  auto result = GetPackageFamilyName(p, &length, family);
  CloseHandle(p);
  return result == ERROR_SUCCESS &&
         !_wcsicmp(family, L"OpenAI.Codex_2p2nqsd0c76g0");
}
inline std::vector<HWND> hosts() {
  std::vector<HWND> list;
  EnumWindows(
      [](HWND w, LPARAM param) -> BOOL {
        if (officialWindow(w))
          reinterpret_cast<std::vector<HWND> *>(param)->push_back(w);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&list));
  return list;
}
struct Geometry {
  ComPtr<IUIAutomation> api;
  ComPtr<IUIAutomationElement> card;
  ComPtr<IUIAutomationElement> document;
  ComPtr<IUIAutomationElement> editor;
  std::string title() {
    BSTR name{};
    if (!document || FAILED(document->get_CurrentName(&name)) || !name)
      return {};
    int length = SysStringLen(name);
    int bytes = WideCharToMultiByte(CP_UTF8, 0, name, length, nullptr, 0,
                                    nullptr, nullptr);
    std::string result(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, name, length, result.data(), bytes, nullptr,
                        nullptr);
    SysFreeString(name);
    return result;
  }
  HWND window{};
  ULONGLONG scan{}, lostSince{};
  RECT bounds{};
  int detectedLang = -1; // -1 unknown, 0 English, 1 Chinese
  Geometry() {
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&api));
  }
  bool attachFromEdit(IUIAutomationElement *edit) {
    if (!edit || !api)
      return false;
    ComPtr<IUIAutomationTreeWalker> walker;
    api->get_ControlViewWalker(&walker);
    ComPtr<IUIAutomationElement> parent;
    if (!walker || FAILED(walker->GetParentElement(edit, &parent)) || !parent)
      return false;
    RECT b{};
    if (FAILED(parent->get_CurrentBoundingRectangle(&b)) || b.right <= b.left)
      return false;
    card = parent;
    editor = edit;
    bounds = b;
    ComPtr<IUIAutomationElement> ancestor = card;
    for (int depth = 0; ancestor && depth < 32; ++depth) {
      CONTROLTYPEID type{};
      ancestor->get_CurrentControlType(&type);
      if (type == UIA_DocumentControlTypeId) {
        document = ancestor;
        break;
      }
      ComPtr<IUIAutomationElement> next;
      walker->GetParentElement(ancestor.Get(), &next);
      ancestor = next;
    }
    return true;
  }
  bool findProseMirrorDown(IUIAutomationElement *node,
                           IUIAutomationTreeWalker *walker, int depth,
                           int &budget) {
    ComPtr<IUIAutomationElement> child;
    walker->GetFirstChildElement(node, &child);
    while (child && budget-- > 0) {
      BSTR cls{};
      bool match = false;
      if (SUCCEEDED(child->get_CurrentClassName(&cls)) && cls) {
        match = (wcscmp(cls, L"ProseMirror") == 0);
        SysFreeString(cls);
      }
      if (!match) {
        CONTROLTYPEID type{};
        if (SUCCEEDED(child->get_CurrentControlType(&type)) &&
            type == UIA_EditControlTypeId)
          match = true;
      }
      if (match && attachFromEdit(child.Get()))
        return true;
      if (depth < 3 &&
          findProseMirrorDown(child.Get(), walker, depth + 1, budget))
        return true;
      ComPtr<IUIAutomationElement> next;
      walker->GetNextSiblingElement(child.Get(), &next);
      child = next;
    }
    return false;
  }
  bool matchProseMirror(IUIAutomationElement *start) {
    if (!api || !start)
      return false;
    ComPtr<IUIAutomationTreeWalker> walker;
    api->get_ControlViewWalker(&walker);
    if (!walker)
      return false;
    ComPtr<IUIAutomationElement> cur = start;
    for (int depth = 0; cur && depth < 8; ++depth) {
      BSTR cls{};
      bool isEdit = false, isCard = false;
      if (SUCCEEDED(cur->get_CurrentClassName(&cls)) && cls) {
        isEdit = (wcscmp(cls, L"ProseMirror") == 0);
        isCard = (wcscmp(cls, L"contents") == 0);
        SysFreeString(cls);
      }
      if (isEdit)
        return attachFromEdit(cur.Get());
      if (isCard) {
        int budget = 32;
        if (findProseMirrorDown(cur.Get(), walker.Get(), 0, budget))
          return true;
      }
      ComPtr<IUIAutomationElement> parent;
      if (FAILED(walker->GetParentElement(cur.Get(), &parent)))
        break;
      cur = parent;
    }
    return false;
  }
  bool tryPointHit(POINT pt) {
    ComPtr<IUIAutomationElement> hit;
    if (!api || FAILED(api->ElementFromPoint(pt, &hit)) || !hit)
      return false;
    return matchProseMirror(hit.Get());
  }
  bool tryFocused(const RECT &client) {
    ComPtr<IUIAutomationElement> focused;
    if (!api || FAILED(api->GetFocusedElement(&focused)) || !focused)
      return false;
    RECT b{};
    if (FAILED(focused->get_CurrentBoundingRectangle(&b)) || b.right <= b.left ||
        b.left < client.left - 4 || b.right > client.right + 4 ||
        b.top < client.top - 4 || b.bottom > client.bottom + 4)
      return false;
    return matchProseMirror(focused.Get());
  }
  bool update(HWND w, const RECT *relHint = nullptr) {
    if (window != w) {
      card.Reset();
      editor.Reset();
      document.Reset();
      window = w;
      scan = 0;
      lostSince = 0;
      bounds = {};
      detectedLang = -1;
    }
    if (!api || !w)
      return false;
    BOOL offscreen = TRUE;
    if (card && SUCCEEDED(card->get_CurrentIsOffscreen(&offscreen)) &&
        !offscreen && SUCCEEDED(card->get_CurrentBoundingRectangle(&bounds)) &&
        bounds.right > bounds.left) {
      lostSince = 0;
      return true;
    }
    card.Reset();
    editor.Reset();

    RECT client{};
    if (GetClientRect(w, &client)) {
      MapWindowPoints(w, nullptr, reinterpret_cast<POINT *>(&client), 2);
      if (tryFocused(client)) {
        lostSince = 0;
        return true;
      }
      if (relHint && relHint->right > relHint->left &&
          relHint->bottom > relHint->top) {
        LONG hx = client.left + (relHint->left + relHint->right) / 2;
        POINT hints[] = {
            {hx, client.top + relHint->top +
                     std::min<LONG>(28, (relHint->bottom - relHint->top) / 3)},
            {hx, client.top + (relHint->top + relHint->bottom) / 2}};
        for (POINT pt : hints) {
          if (tryPointHit(pt)) {
            lostSince = 0;
            return true;
          }
        }
      }
      int dpi = GetDpiForWindow(w);
      auto dip = [dpi](int n) { return MulDiv(n, dpi > 0 ? dpi : 96, 96); };
      LONG cw = client.right - client.left;
      LONG ch = client.bottom - client.top;
      if (cw > dip(300) && ch > dip(200)) {
        LONG x62 = client.left + cw * 62 / 100;
        LONG x50 = client.left + cw * 50 / 100;
        POINT probes[] = {
            {x62, client.bottom - dip(72)},
            {x62, client.bottom - dip(112)},
            {x62, client.bottom - dip(46)},
            {x50, client.bottom - dip(72)},
            {x50, client.bottom - dip(112)},
            {x62, client.top + ch * 50 / 100},
            {x62, client.top + ch * 58 / 100},
            {x62, client.top + ch * 42 / 100},
            {x50, client.top + ch * 52 / 100}};
        for (POINT pt : probes) {
          if (tryPointHit(pt)) {
            lostSince = 0;
            return true;
          }
        }
      }
    }

    auto now = GetTickCount64();
    if (!lostSince)
      lostSince = now;
    if (now - lostSince < 2500 || now - scan < 5000)
      return false;
    scan = now;
    ComPtr<IUIAutomationElement> root, edit;
    ComPtr<IUIAutomationCondition> condition;
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(L"ProseMirror");
    api->CreatePropertyCondition(UIA_ClassNamePropertyId, value, &condition);
    VariantClear(&value);
    if (!condition)
      return false;
    if (document) {
      if (SUCCEEDED(document->FindFirst(TreeScope_Descendants, condition.Get(),
                                        &edit)) &&
          edit && attachFromEdit(edit.Get())) {
        lostSince = 0;
        return true;
      }
      document.Reset();
      return false;
    }
    if (FAILED(api->ElementFromHandle(w, &root)) || !root)
      return false;
    if (FAILED(
            root->FindFirst(TreeScope_Descendants, condition.Get(), &edit)) ||
        !edit)
      return false;
    if (attachFromEdit(edit.Get())) {
      lostSince = 0;
      return true;
    }
    return false;
  }
  // Finds the widest empty horizontal span in the composer's bottom toolbar
  // row (between "＋ 帮我批准" on the left and "GPT-6.2 Sol 中 🎤 ●" on the
  // right). Result is in screen pixels. Returns false when no usable gap.
  bool toolbarGap(RECT &gap, int dpi) {
    if (!api || !card || !editor)
      return false;
    auto dip = [dpi](int n) { return MulDiv(n, dpi > 0 ? dpi : 96, 96); };
    RECT er{}, cr = bounds;
    if (FAILED(editor->get_CurrentBoundingRectangle(&er)) || er.bottom <= er.top)
      return false;
    ComPtr<IUIAutomationTreeWalker> walker;
    api->get_ControlViewWalker(&walker);
    if (!walker)
      return false;

    std::vector<RECT> items;
    int cjkHits = 0, latinHits = 0;
    int budget = 160; // hard cap on cross-process calls per scan
    std::function<void(IUIAutomationElement *, int)> visit =
        [&](IUIAutomationElement *node, int depth) {
          ComPtr<IUIAutomationElement> child;
          walker->GetFirstChildElement(node, &child);
          while (child && budget-- > 0) {
            BOOL same = FALSE;
            api->CompareElements(child.Get(), editor.Get(), &same);
            if (!same) { // skip the ProseMirror subtree (draft text)
              CONTROLTYPEID type{};
              RECT b{};
              child->get_CurrentControlType(&type);
              child->get_CurrentBoundingRectangle(&b);
              bool leaf = type == UIA_ButtonControlTypeId ||
                          type == UIA_ComboBoxControlTypeId ||
                          type == UIA_SplitButtonControlTypeId ||
                          type == UIA_TextControlTypeId ||
                          type == UIA_HyperlinkControlTypeId ||
                          type == UIA_ImageControlTypeId ||
                          type == UIA_CheckBoxControlTypeId ||
                          type == UIA_MenuItemControlTypeId ||
                          type == UIA_RadioButtonControlTypeId;
              if (leaf) {
                if (b.right > b.left && b.bottom > b.top) {
                  items.push_back(b);
                  if (type == UIA_ButtonControlTypeId ||
                      type == UIA_TextControlTypeId) {
                    BSTR name{};
                    if (SUCCEEDED(child->get_CurrentName(&name)) && name) {
                      bool hasCjk = false, hasLatin = false;
                      UINT len = SysStringLen(name);
                      for (UINT k = 0; k < len; ++k) {
                        wchar_t ch = name[k];
                        if (ch >= 0x4E00 && ch <= 0x9FFF) { hasCjk = true; break; }
                        if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'))
                          hasLatin = true;
                      }
                      if (hasCjk) ++cjkHits;
                      else if (hasLatin && len >= 3) ++latinHits;
                      SysFreeString(name);
                    }
                  }
                }
              } else if (depth < 6) {
                visit(child.Get(), depth + 1);
              }
            }
            ComPtr<IUIAutomationElement> next;
            walker->GetNextSiblingElement(child.Get(), &next);
            child = next;
          }
        };
    visit(card.Get(), 0);
    if (cjkHits > 0) detectedLang = 1;
    else if (latinHits > 0) detectedLang = 0;

    if (budget <= 0) return false;

    // Keep elements in the row below the editor, inside the card.
    std::vector<RECT> row;
    for (auto &b : items) {
      LONG cy = (b.top + b.bottom) / 2;
      if (cy > er.bottom - dip(2) && b.left >= cr.left - 1 &&
          b.right <= cr.right + 1 && b.bottom <= cr.bottom + 1 &&
          b.bottom - b.top <= dip(48))
        row.push_back(b);
    }
    if (row.empty())
      return false;
    std::vector<LONG> centers;
    for (auto &b : row) centers.push_back((b.top + b.bottom) / 2);
    std::nth_element(centers.begin(), centers.begin() + centers.size() / 2,
                     centers.end());
    LONG mid = centers[centers.size() / 2];
    LONG top = LONG_MAX, bottom = LONG_MIN;
    std::vector<std::pair<LONG, LONG>> spans;
    for (auto &b : row) {
      if (std::abs((b.top + b.bottom) / 2 - mid) > dip(14))
        continue;
      spans.push_back({b.left, b.right});
      top = std::min(top, b.top);
      bottom = std::max(bottom, b.bottom);
    }
    if (spans.empty())
      return false;
    // Card padding acts as virtual items on both edges.
    spans.push_back({cr.left, cr.left + dip(12)});
    spans.push_back({cr.right - dip(12), cr.right});
    std::sort(spans.begin(), spans.end());
    LONG bestL = 0, bestR = 0, reach = spans.front().second;
    for (size_t i = 1; i < spans.size(); ++i) {
      if (spans[i].first > reach && spans[i].first - reach > bestR - bestL) {
        bestL = reach;
        bestR = spans[i].first;
      }
      reach = std::max(reach, spans[i].second);
    }
    if (bestR - bestL < dip(120))
      return false;
    gap = {bestL, top, bestR, bottom};
    return true;
  }
};
