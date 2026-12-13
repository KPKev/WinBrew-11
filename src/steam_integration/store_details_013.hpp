// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Playden contributors
// Store response parser from leolobato/playden-ps5 v0.13.0 (7be4f0725155),
// src/steam/store_details_service.cpp. Adapted to the Vapor presentation model.
#pragma once
#include "steam/backend/json.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ww::steam_integration::store_details {
namespace json = playden::steam::json;
struct StoreDetails {
  std::string description, controller_support, drm_notice, account_notice, header_url;
  std::vector<std::string> genres;
  bool vac = false;
};

// The store's category for "Valve Anti-Cheat enabled".
constexpr std::uint64_t kVacCategory = 8;

inline bool AsciiLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

inline char AsciiLower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Where a tag name ends: at a space, '/' or the closing '>'. "<br-note>" is not <br>.
inline bool NameEnds(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/' || c == '>'; }

// What earlier tag scans learned about the rest of the text, so a long run of '<' stays linear.
struct TagScan {
  bool unquoted = false;  // a quote was never closed: tags end at their first '>' from then on
  bool unclosed = false;  // no '>' is left: every later '<' is text
};

// A tag at `at` (a '<' followed by a letter, '/' or '!', closed by a '>' outside quotes; a comment by "-->"): its
// length, or 0 when the '<' is only text. A tag whose quote never closes ends at its first '>'.
inline std::size_t TagLength(std::string_view html, std::size_t at, TagScan& scan) {
  bool& unclosed = scan.unclosed;
  if (unclosed || at + 1 >= html.size()) return 0;
  const char next = html[at + 1];
  if (!AsciiLetter(next) && next != '/' && next != '!') return 0;
  if (html.substr(at, 4) == "<!--") {
    const auto close = html.find("-->", at + 4);
    if (close != std::string_view::npos) return close + 3 - at;
    unclosed = true;
    return 0;
  }
  if (!scan.unquoted) {
    char quote = 0;
    for (std::size_t index = at + 1; index < html.size(); ++index) {
      const char c = html[index];
      if (quote) {
        if (c == quote) quote = 0;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '>') {
        return index - at + 1;
      }
    }
    scan.unquoted = true;  // "<a title=don't>": fall back to the first '>'
  }
  const auto close = html.find('>', at + 1);
  if (close != std::string_view::npos) return close - at + 1;
  unclosed = true;
  return 0;
}

// <br>, <BR>, <br/>, <br /> and the like.
inline bool LineBreakTag(std::string_view tag) {
  return tag.size() >= 4 && AsciiLower(tag[1]) == 'b' && AsciiLower(tag[2]) == 'r' && NameEnds(tag[3]);
}

// <b>, </a>, <span â€¦> and the other tags that only style text inside a line: they leave nothing behind, so
// "<a>Account</a>:" stays "Account:". Any other tag separates words.
inline bool InlineTag(std::string_view tag) {
  std::size_t at = tag.size() > 1 && tag[1] == '/' ? 2 : 1;
  std::string name;
  for (; at < tag.size() && AsciiLetter(tag[at]) && name.size() < 8; ++at) name += AsciiLower(tag[at]);
  if (at >= tag.size() || !NameEnds(tag[at])) return false;
  static constexpr std::string_view kInline[] = {"a", "b", "i", "u", "em", "strong", "span", "font", "small", "sup", "sub"};
  for (const auto inline_name : kInline)
    if (name == inline_name) return true;
  return false;
}

inline void AppendUtf8(std::string& out, std::uint32_t code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
}

// The entity at `at` ('&'), decoded onto `out`: its length, or 0 when it is not one this knows (the '&' stays text).
inline std::size_t DecodeEntity(std::string_view text, std::size_t at, std::string& out) {
  static const std::pair<std::string_view, std::string_view> kNamed[] = {
      {"&amp;", "&"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "},
      {"&reg;", "\xC2\xAE"}, {"&trade;", "\xE2\x84\xA2"}, {"&copy;", "\xC2\xA9"}};
  for (const auto& [entity, value] : kNamed)
    if (text.substr(at, entity.size()) == entity) {
      out += value;
      return entity.size();
    }
  // &#39; or &#x27;: a code point.
  if (text.substr(at, 2) != "&#") return 0;
  std::size_t index = at + 2;
  const bool hex = index < text.size() && (text[index] == 'x' || text[index] == 'X');
  if (hex) ++index;
  std::uint32_t code = 0;
  std::size_t digits = 0;
  for (; index < text.size() && code <= 0x10FFFF; ++index, ++digits) {
    const char c = text[index];
    int value = -1;
    if (c >= '0' && c <= '9') value = c - '0';
    else if (hex && AsciiLower(c) >= 'a' && AsciiLower(c) <= 'f') value = AsciiLower(c) - 'a' + 10;
    if (value < 0) break;
    code = code * (hex ? 16 : 10) + static_cast<std::uint32_t>(value);
  }
  if (digits == 0 || index >= text.size() || text[index] != ';') return 0;
  if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return 0;
  AppendUtf8(out, code < 0x20 || code == 0xA0 ? ' ' : code);  // a control character or no-break space is a space
  return index - at + 1;
}

// The store writes HTML: tags go (see InlineTag), <br> becomes a line break when `breaks` (else a space), entities become their
// characters, and runs of spaces collapse. Empty lines go, and so do the spaces at either end of each line.
inline std::string PlainText(std::string_view html, bool breaks) {
  std::string text;
  text.reserve(html.size());
  TagScan scan;
  for (std::size_t at = 0; at < html.size();) {
    if (html[at] == '<') {
      if (const auto length = TagLength(html, at, scan)) {
        const auto tag = html.substr(at, length);
        if (breaks && LineBreakTag(tag)) text += '\n';
        else if (!InlineTag(tag)) text += ' ';
        at += length;
        continue;
      }
    }
    if (html[at] == '&') {
      if (const auto length = DecodeEntity(html, at, text)) {
        at += length;
        continue;
      }
    }
    if (html.substr(at, 2) == "\xC2\xA0") {  // a no-break space, as the text itself
      text += ' ';
      at += 2;
      continue;
    }
    const char c = html[at++];
    text += c == '\t' || c == '\r' || c == '\n' ? ' ' : c;
  }
  std::string plain;
  plain.reserve(text.size());
  for (std::size_t start = 0; start <= text.size();) {
    auto end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    std::string line;
    for (std::size_t index = start; index < end; ++index) {
      if (text[index] != ' ') line += text[index];
      else if (!line.empty() && line.back() != ' ') line += ' ';
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (!line.empty()) plain += (plain.empty() ? "" : "\n") + line;
    start = end + 1;
  }
  return plain;
}

// A notice the store lists, in Steam's words as plain text: each <br> starts a new line, and no markup is left. Not
// a string, or nothing but markup and spaces: none.
inline std::string Notice(const json::Value* value) {
  if (!value || !value->is_string()) return {};
  return PlainText(value->text(), true);
}

// Steam now supplies per-game, content-addressed header paths in appdetails.
inline bool IsStoreHeader(std::uint32_t app, std::string_view url) {
  if (url.size() > 512) return false;
  for (const auto host : {"shared.akamai.steamstatic.com", "shared.fastly.steamstatic.com",
                          "shared.cloudflare.steamstatic.com"}) {
    const auto prefix = std::string("https://") + host + "/store_item_assets/steam/apps/" + std::to_string(app) + "/";
    if (!url.starts_with(prefix)) continue;
    auto leaf = url.substr(prefix.size());
    const auto timestamp = leaf.find("?t=");
    if (timestamp != leaf.npos) {
      const auto digits = leaf.substr(timestamp + 3);
      if (digits.empty() || digits.find_first_not_of("0123456789") != digits.npos) return false;
      leaf = leaf.substr(0, timestamp);
    }
    const auto slash = leaf.find('/');
    if (slash != leaf.npos) {
      const auto hash = leaf.substr(0, slash);
      if (hash.size() != 40 || hash.find_first_not_of("0123456789abcdefABCDEF") != hash.npos) return false;
      leaf.remove_prefix(slash + 1);
    }
    return leaf == "header.jpg";
  }
  return false;
}

inline std::optional<StoreDetails> ParseStoreDetails(std::uint32_t id, std::string_view body) {
  const auto root = json::Parse(body, {2 * 1024 * 1024, 32, 1 << 17, 512 * 1024});
  if (!root || !root->is_object()) return std::nullopt;
  const auto* entry = root->Find(std::to_string(id));
  if (!entry || !entry->is_object()) return std::nullopt;
  const auto* success = entry->Find("success");
  const auto* data = entry->Find("data");
  if (!success || !success->is_bool() || !success->boolean() || !data || !data->is_object()) return std::nullopt;
  const auto* app = data->Find("steam_appid");
  if (!app || app->AsUint64() != std::optional<std::uint64_t>(id)) return std::nullopt;
  StoreDetails details;
  if (const auto* text = data->Find("short_description"); text && text->is_string())
    details.description = PlainText(text->text(), false);
  if (const auto* genres = data->Find("genres"); genres && genres->is_array())
    for (const auto& genre : genres->array())
      if (const auto* name = genre.Find("description"); name && name->is_string() && !name->text().empty())
        details.genres.push_back(PlainText(name->text(), false));
  if (const auto* support = data->Find("controller_support"); support && support->is_string())
    details.controller_support = support->text();
  if (const auto* categories = data->Find("categories"); categories && categories->is_array())
    for (const auto& category : categories->array())
      if (const auto* id = category.Find("id"); id && id->AsUint64() == std::optional<std::uint64_t>(kVacCategory))
        details.vac = true;
  if (const auto* header = data->Find("header_image"); header && header->is_string() && IsStoreHeader(id, header->text()))
    details.header_url = header->text();
  details.drm_notice = Notice(data->Find("drm_notice"));
  details.account_notice = Notice(data->Find("ext_user_account_notice"));
  return details;
}
}  // namespace ww::steam_integration::store_details
