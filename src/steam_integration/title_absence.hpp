// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
namespace ww::steam_integration {
enum class TitleObservation { absent, present, unknown };
bool IsVaporTitleId(const std::string& title);
// Positive or negative only when the inventory and associated native install agree.
TitleObservation ObserveHomeTitle(TitleObservation inventory, TitleObservation native_install);
TitleObservation ObserveManualTitle(std::string_view records, const std::string& title,
                                    std::string_view source_root = "/data/homebrew");
// An empty source root preserves receipts from the fixed legacy installation.
std::string HomeRegistrationReceipt(std::string_view title, std::uint64_t device,
                                   std::uint64_t inode, std::string_view source_root);
struct TitleAbsenceInputs {
  std::function<TitleObservation(const std::string&)> runtime_record;
  std::function<TitleObservation(const std::string&)> database;
  std::function<TitleObservation(const std::string&)> shadowmount;
  std::function<TitleObservation(const std::string&)> homebrew_source;
  std::function<TitleObservation(const std::string&)> native_install;
};
// Must run on a worker: database and ShadowMount observations may block.
// Any unavailable or inconclusive source prevents an absence claim.
TitleObservation VerifyTitleAbsent(const std::string& title, const TitleAbsenceInputs& inputs);
}
