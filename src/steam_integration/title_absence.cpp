// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_absence.hpp"
namespace ww::steam_integration {
bool IsVaporTitleId(const std::string& title) {
  if (title.size() != 9 || title.compare(0, 6, "FAKE78") != 0) return false;
  for (std::size_t i = 6; i < title.size(); ++i) if (title[i] < '0' || title[i] > '9') return false;
  return true;
}
TitleObservation ObserveHomeTitle(TitleObservation inventory, TitleObservation native_install) {
  return inventory == native_install ? inventory : TitleObservation::unknown;
}
TitleObservation ObserveManualTitle(std::string_view records, const std::string& title, std::string_view source_root) {
  if (!IsVaporTitleId(title) || records.empty() || records.back() != '\n' ||
      records.find('\0') != std::string_view::npos) return TitleObservation::unknown;
  if (source_root.empty() || source_root.front() != '/' || source_root.back() == '/' ||
      source_root.find_first_of("\t\r\n") != std::string_view::npos) return TitleObservation::unknown;
  const auto source = std::string(source_root) + "/" + title;
  auto result = TitleObservation::unknown;
  bool matched = false;
  while (!records.empty()) {
    const auto end = records.find('\n');
    auto line = records.substr(0, end);
    records.remove_prefix(end + 1);
    const auto first = line.find('\t');
    if (first == std::string_view::npos) continue;
    const auto status = line.substr(0, first);
    line.remove_prefix(first + 1);
    const auto second = line.find('\t');
    if (second == std::string_view::npos) continue;
    const auto id = line.substr(0, second);
    line.remove_prefix(second + 1);
    const auto path = line.substr(0, line.find('\t'));
    if (id != title && path != source) continue;
    if (matched || id != title || path != source) return TitleObservation::unknown;
    matched = true;
    if (status == "installed") result = TitleObservation::present;
    if (status == "deleted") result = TitleObservation::absent;
  }
  return result;
}
std::string HomeRegistrationReceipt(std::string_view title, std::uint64_t device,
                                   std::uint64_t inode, std::string_view source_root) {
  auto receipt = std::string(title) + " " + std::to_string(device) + " " + std::to_string(inode) + "\n";
  if (!source_root.empty()) receipt += std::string(source_root) + "/" + std::string(title) + "\n";
  return receipt;
}
TitleObservation VerifyTitleAbsent(const std::string& title, const TitleAbsenceInputs& inputs) {
  if (!IsVaporTitleId(title)) return TitleObservation::unknown;
  if (!inputs.runtime_record || !inputs.database || !inputs.shadowmount || !inputs.homebrew_source || !inputs.native_install)
    return TitleObservation::unknown;
  bool unknown = false;
  for (const auto* callback : {&inputs.runtime_record, &inputs.database, &inputs.shadowmount, &inputs.homebrew_source, &inputs.native_install}) {
    const auto observed = (*callback)(title);
    if (observed == TitleObservation::present) return TitleObservation::present;
    if (observed != TitleObservation::absent) unknown = true;
  }
  return unknown ? TitleObservation::unknown : TitleObservation::absent;
}
}
