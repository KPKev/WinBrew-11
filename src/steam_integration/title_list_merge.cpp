// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_list_merge.hpp"
#include <set>
namespace ww::steam_integration {
namespace {
constexpr std::size_t kMaxList = 65536;
bool ValidTitle(std::string_view id) {
  if (id.size() != 9 || id.substr(0, 6) != "FAKE78") return false;
  for (char digit : id.substr(6)) if (digit < '0' || digit > '9') return false;
  return true;
}
bool Add(std::string_view text, std::set<std::string>& titles) {
  if (text.size() >= kMaxList) return false;
  for (std::size_t pos = 0; pos < text.size();) {
    const auto end = text.find('\n', pos);
    if (end == std::string_view::npos || end - pos != 9) return false;
    auto id = text.substr(pos, 9);
    if (!ValidTitle(id)) return false;
    titles.emplace(id); pos = end + 1;
  }
  return true;
}
std::optional<std::string> Serialize(const std::set<std::string>& titles) {
  std::string result;
  for (const auto& id : titles) { result += id; result += '\n'; }
  if (result.size() >= kMaxList) return std::nullopt;
  return result;
}
}
std::optional<std::string> MergeTitleLists(std::string_view existing, std::string_view requested) {
  std::set<std::string> titles;
  if (!Add(existing, titles) || !Add(requested, titles)) return std::nullopt;
  return Serialize(titles);
}
std::optional<std::string> RemoveTitleListEntry(std::string_view existing, std::string_view title) {
  std::set<std::string> titles;
  if (!ValidTitle(title) || !Add(existing, titles)) return std::nullopt;
  if (!titles.erase(std::string(title))) return std::string(existing);
  return Serialize(titles);
}
}
