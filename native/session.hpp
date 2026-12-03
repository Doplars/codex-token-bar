#pragma once
#include "usage.hpp"
#include <atomic>
#include <mutex>
#include <objbase.h>
#include <set>
#include <thread>
#include <windows.h>

struct Binding {
  std::mutex mutex;
  std::map<std::string, std::string> windows;
  std::string current() {
    std::lock_guard guard(mutex);
    return windows.size() == 1 ? windows.begin()->second : "";
  }
  void frame(const Json &j) {
    if (!j.is_object() || j.value("type", std::string{}) != "broadcast" ||
        !j.contains("params") || !j["params"].is_object())
      return;
    const auto &p = j["params"];
    auto method = j.value("method", std::string{});
    std::lock_guard guard(mutex);
    if (method == "client-status-changed" &&
        p.value("status", std::string{}) == "disconnected") {
      windows.erase(p.value("clientId", std::string{}));
      return;
    }
    if (method != "thread-stream-following-changed")
      return;
    auto key = j.value("sourceClientId", std::string{});
    auto id = p.value("conversationId", std::string{});
    if (id.size() != 36 ||
        id.find_first_not_of("0123456789abcdefABCDEF-") != std::string::npos ||
        key.empty())
      return;
    if (p.at("following") == true)
      windows[key] = id;
    else if (windows.contains(key) && windows[key] == id)
      windows.erase(key);
  }
  static bool read(HANDLE pipe, void *dst, DWORD n) {
    auto bytes = static_cast<char *>(dst);
    while (n) {
      DWORD got = 0;
      if (!ReadFile(pipe, bytes, n, &got, nullptr) || !got)
        return false;
      bytes += got;
      n -= got;
    }
    return true;
  }
  void monitor() {
    for (;;) {
      HANDLE h =
          CreateFileW(L"\\\\.\\pipe\\codex-ipc", GENERIC_READ | GENERIC_WRITE,
                      0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (h == INVALID_HANDLE_VALUE) {
        Sleep(1200);
        continue;
      }
      GUID g{};
      CoCreateGuid(&g);
      wchar_t guid[40]{};
      StringFromGUID2(g, guid, 40);
      std::wstring wide(guid + 1, 36);
      std::string id(wide.begin(), wide.end());
      auto request = Json{{"type", "request"},
                          {"requestId", id},
                          {"sourceClientId", "composer-meter"},
                          {"version", 0},
                          {"method", "initialize"},
                          {"params", {{"clientType", "composer-meter"}}}}
                         .dump();
      DWORD len = request.size(), written = 0;
      std::string frameBytes(reinterpret_cast<char *>(&len), 4);
      frameBytes += request;
      if (WriteFile(h, frameBytes.data(), frameBytes.size(), &written,
                    nullptr) &&
          written == frameBytes.size()) {
        while (read(h, &len, 4) && len > 0 && len <= 32 * 1024 * 1024) {
          std::string data(len, '\0');
          if (!read(h, data.data(), len))
            break;
          try {
            frame(Json::parse(data));
          } catch (const Json::exception &) {
          }
        }
      }
      CloseHandle(h);
      {
        std::lock_guard guard(mutex);
        windows.clear();
      }
      Sleep(500);
    }
  }
};
inline fs::path codexHome() {
  const wchar_t *home = _wgetenv(L"CODEX_HOME");
  if (home && *home)
    return fs::path(home);
  const wchar_t *profile = _wgetenv(L"USERPROFILE");
  return profile && *profile ? fs::path(profile) / L".codex" : fs::path{};
}
struct Titles {
  fs::file_time_type stamp{};
  std::map<std::string, std::string> unique;
  std::string resolve(const std::string &title) {
    if (title.empty())
      return {};
    const auto path = codexHome() / L"session_index.jsonl";
    std::error_code ec;
    auto modified = fs::last_write_time(path, ec);
    if (ec)
      return {};
    if (stamp != modified) {
      std::ifstream file(path);
      if (!file)
        return {};
      std::map<std::string, std::string> latest;
      std::string line;
      while (std::getline(file, line)) {
        auto row = Json::parse(line, nullptr, false);
        if (row.is_object() && row.contains("id") && row["id"].is_string() &&
            row.contains("thread_name") && row["thread_name"].is_string())
          latest[row["id"].get<std::string>()] =
              row["thread_name"].get<std::string>();
      }
      unique.clear();
      for (auto &[id, name] : latest) {
        if (!unique.emplace(name, id).second)
          unique[name].clear();
      }
      stamp = modified;
    }
    auto it = unique.find(title);
    return it == unique.end() ? std::string{} : it->second;
  }
};
inline fs::path locate(const std::string &id) {
  fs::path root = codexHome();
  for (auto dir : {L"sessions", L"archived_sessions"}) {
    std::error_code ec;
    for (fs::recursive_directory_iterator
             it(root / dir, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end && !ec; it.increment(ec)) {
      if (it->path().filename().wstring().ends_with(
              std::wstring(id.begin(), id.end()) + L".jsonl"))
        return it->path();
    }
  }
  return {};
}
