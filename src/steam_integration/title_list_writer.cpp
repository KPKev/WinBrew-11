// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_list_writer.hpp"
#include "title_list_merge.hpp"
namespace ww::steam_integration {
namespace {
auto MakeTitleListUpdate(CoordinatedTitleList& list,
    std::optional<std::string> (*update)(std::string_view, std::string_view)) {
  return [&list, update](const std::string& requested, std::string* error) {
    if (error) error->clear();
    auto fail = [error](const char* text) { if (error) *error = text; return false; };
    const auto existing = list.Read();
    if (!existing) return fail("The existing console title list could not be read safely.");
    const auto replacement = update(*existing, requested);
    if (!replacement) return fail("The console title list or requested title is invalid.");
    switch (list.ReplaceIfUnchanged(*existing, *replacement)) {
      case TitleListReplace::written: return true;
      case TitleListReplace::changed: return fail("The console title list changed during the update.");
      case TitleListReplace::unavailable: return fail("Coordinated console title-list writing is unavailable.");
    }
    return fail("The console title list could not be updated.");
  };
}
}
std::function<bool(const std::string&, std::string*)> MakeTitleListWriter(CoordinatedTitleList& list) {
  return MakeTitleListUpdate(list, MergeTitleLists);
}
std::function<bool(const std::string&, std::string*)> MakeTitleListRemover(CoordinatedTitleList& list) {
  return MakeTitleListUpdate(list, RemoveTitleListEntry);
}
}
