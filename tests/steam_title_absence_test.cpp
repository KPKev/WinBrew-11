#include "../src/steam_integration/title_absence.hpp"
#include <cassert>
using namespace ww::steam_integration;
int main() {
  TitleObservation observations[5] = {TitleObservation::absent, TitleObservation::absent, TitleObservation::absent,
                                      TitleObservation::absent, TitleObservation::absent};
  auto fn = [&](int i) { return [&, i](const std::string& title) { assert(title == "FAKE78008"); return observations[i]; }; };
  TitleAbsenceInputs inputs{fn(0), fn(1), fn(2), fn(3), fn(4)};
  assert(VerifyTitleAbsent("FAKE78008", inputs) == TitleObservation::absent);
  assert(VerifyTitleAbsent("FAKE77031", inputs) == TitleObservation::unknown);
  for (auto& observation : observations) {
    observation = TitleObservation::unknown; assert(VerifyTitleAbsent("FAKE78008", inputs) == TitleObservation::unknown);
    observation = TitleObservation::present; assert(VerifyTitleAbsent("FAKE78008", inputs) == TitleObservation::present);
    observation = TitleObservation::absent;
  }
  inputs.database = {}; assert(VerifyTitleAbsent("FAKE78008", inputs) == TitleObservation::unknown);
  const auto absent = TitleObservation::absent, present = TitleObservation::present, unknown = TitleObservation::unknown;
  assert(ObserveHomeTitle(absent, absent) == absent);
  assert(ObserveHomeTitle(present, present) == present);
  assert(ObserveHomeTitle(absent, present) == unknown);
  assert(ObserveHomeTitle(present, absent) == unknown);
  assert(ObserveHomeTitle(absent, unknown) == unknown);
  assert(ObserveHomeTitle(unknown, absent) == unknown);
  assert(ObserveManualTitle("installed\tFAKE78008\t/data/homebrew/FAKE78008\tGame\n", "FAKE78008") == present);
  assert(ObserveManualTitle("deleted\tFAKE78008\t/data/homebrew/FAKE78008\tGame\n", "FAKE78008") == absent);
  assert(ObserveManualTitle("deleted\tFAKE78008\t/mnt/ext0/homebrew/FAKE78008\tGame\n", "FAKE78008") == unknown);
  const std::string portable = "/mnt/ext0/homebrew/PPSA77382/userdata/app-state/wine11-steam/data/homebrew";
  assert(ObserveManualTitle("deleted\tFAKE78008\t" + portable + "/FAKE78008\tGame\n", "FAKE78008", portable) == absent);
  assert(ObserveManualTitle("deleted\tFAKE78008\t/data/homebrew/FAKE78008\tGame\n", "FAKE78008", portable) == unknown);
  const std::string old_portable = "/data/homebrew/PPSA77382/userdata/app-state/wine11-steam/data/homebrew";
  const auto old_receipt = HomeRegistrationReceipt("FAKE78008", 4, 12, old_portable);
  const auto moved_receipt = HomeRegistrationReceipt("FAKE78008", 4, 12, portable);
  assert(old_receipt != moved_receipt);  // A same-volume move can preserve device and inode.
  assert(moved_receipt == "FAKE78008 4 12\n" + portable + "/FAKE78008\n");
  assert(HomeRegistrationReceipt("FAKE78008", 4, 12, "") == "FAKE78008 4 12\n");
  assert(ObserveManualTitle("deleted\tFAKE78009\t/data/homebrew/FAKE78008\tGame\n", "FAKE78008") == unknown);
  assert(ObserveManualTitle("deleted\tFAKE78008\t/data/homebrew/FAKE78008\tGame", "FAKE78008") == unknown);
  assert(ObserveManualTitle("installed\tFAKE78008\t/data/homebrew/FAKE78008\n"
                            "deleted\tFAKE78008\t/data/homebrew/FAKE78008\n", "FAKE78008") == unknown);
}
