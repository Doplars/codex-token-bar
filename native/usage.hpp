#pragma once
#include "vendor/json.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>
using Json = nlohmann::json;
namespace fs = std::filesystem;
struct Counts {
  int64_t in{}, out{}, cache{}, total{};
  static Counts read(const Json &j) {
    return {j.value("input_tokens", 0LL), j.value("output_tokens", 0LL),
            j.value("cached_input_tokens", 0LL), j.value("total_tokens", 0LL)};
  }
  Counts operator-(const Counts &b) const {
    return {in - b.in, out - b.out, cache - b.cache, total - b.total};
  }
};
struct Turn {
  std::string id;
  Counts base, usage;
  bool known{}, counted{}, done{};
  double speed{};
};
struct Ledger {
  Counts cumulative;
  std::vector<Turn> turns;
  int64_t context{}, limit{};
  bool seen{}, inherited{};
  void apply(const Json &row) {
    const auto &p = row.at("payload");
    if (!p.is_object())
      return;
    auto type = p.value("type", std::string{});
    if (type == "task_started") {
      auto id = p.value("turn_id", std::string{});
      if (turns.empty() || turns.back().id != id)
        turns.push_back(
            {id, cumulative, {}, seen || (turns.empty() && !inherited)});
      limit = p.value("model_context_window", limit);
    }
    if (type == "token_count" && p.contains("info") && p["info"].is_object()) {
      const auto &info = p["info"];
      if (!info.contains("total_token_usage") ||
          !info["total_token_usage"].is_object())
        return;
      Counts next = Counts::read(info["total_token_usage"]);
      if (!turns.empty()) {
        auto &turn = turns.back();
        if (next.in < cumulative.in || next.out < cumulative.out ||
            next.cache < cumulative.cache)
          turn.known = false;
        turn.usage = next - turn.base;
        turn.counted = true;
      }
      cumulative = next;
      seen = true;
      if (info.contains("last_token_usage") &&
          info["last_token_usage"].is_object())
        context = info["last_token_usage"].value("total_tokens", 0LL);
      if (info.contains("model_context_window") &&
          info["model_context_window"].is_number_integer())
        limit = info["model_context_window"].get<int64_t>();
    }
    if (turns.empty() || p.value("turn_id", std::string{}) != turns.back().id)
      return;
    auto &turn = turns.back();
    if (type == "task_complete" || type == "turn_aborted")
      turn.done = true;
    if (type == "item_completed" && p.contains("item") &&
        p["item"].is_object() &&
        p["item"].value("type", std::string{}) == "AgentMessage") {
      auto ms = p.value("completed_at_ms", 0LL) - p.value("started_at_ms", 0LL);
      auto n = p.value("content_token_count", 0LL);
      if (ms >= 250 && n > 0)
        turn.speed = 1000.0 * n / ms;
    }
  }
};
struct Tail {
  fs::path path;
  uintmax_t offset{};
  Ledger ledger;
  void update() {
    std::error_code ec;
    auto size = fs::file_size(path, ec);
    if (ec || size == offset)
      return;
    if (size < offset) {
      offset = 0;
      ledger = {};
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.seekg(offset))
      return;
    std::string line;
    while (std::getline(file, line)) {
      if (file.eof())
        break; // A writer can still be appending this record.
      offset = static_cast<uintmax_t>(file.tellg());
      auto row = Json::parse(line, nullptr, false);
      if (row.is_object() &&
          row.value("type", std::string{}) == "session_meta" &&
          row.contains("payload") && row["payload"].is_object()) {
        const auto &meta = row["payload"];
        ledger.inherited = meta.contains("forked_from_id") &&
                           !meta["forked_from_id"].is_null();
      }
      if (row.is_object() && row.value("type", std::string{}) == "event_msg") {
        try {
          ledger.apply(row);
        } catch (const Json::exception &) {
        }
      }
    }
  }
};
