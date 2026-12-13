// SPDX-License-Identifier: GPL-3.0-or-later
// Optional network smoke using only public data and a fresh WinBrew folder.
#include "shell.hpp"
#include "steam_integration/artwork.hpp"
#include "steam_integration/backend_updates.hpp"
#include "steam_integration/runtime.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const std::filesystem::path root(argv[1]);
  if (!std::filesystem::create_directory(root)) return 2;
  const auto state = root / "userdata/app-state";
  std::filesystem::create_directories(state);
  std::filesystem::permissions(state, std::filesystem::perms::owner_all);
  std::filesystem::create_directory(root / "sce_sys");
  std::ofstream(root / "sce_sys/param.json") << R"({"titleId":"PPSA77382","contentVersion":"01.018.000"})";
  auto updater = ww::steam_integration::CreatePortableBackendUpdates(argv[2], state.string());
  if (!updater) return 1;
  ww::steam_integration::Runtime runtime(state.string(), argv[2], true);
  runtime.AttachBackendUpdates(std::move(updater));
  auto shell = std::make_unique<ww::Shell>();
  if (!shell->init("assets")) return 2;
  shell->steam = &runtime.ui();
  shell->activate(35);
  shell->activate(4000);
  if (!shell->backend_updates_modal) return 1;
  shell->activate(4001);

  // The public artwork request needs no signed-in test account.
  ww::steam_integration::ArtworkService artwork(argv[2]);
  constexpr unsigned portal2 = 620;
  artwork.Request(portal2);
  std::size_t image_bytes = 0, description_bytes = 0;
  std::string genres;
  ww::BackendUpdateStatus release;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(48);
  while (std::chrono::steady_clock::now() < end) {
    shell->tick();
    ww::SteamArtwork result;
    if (artwork.Take(portal2, result)) {
      if (!result.hero.empty()) image_bytes = result.hero.size();
      if (!result.description.empty()) description_bytes = result.description.size();
      if (!result.genres.empty()) genres = result.genres;
    }
    release = runtime.ui().backend_update_status();
    if (image_bytes && description_bytes && !genres.empty() && !release.latest_upstream.empty() &&
        release.phase != ww::BackendUpdatePhase::checking) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  shell->draw();
  std::printf("Portal 2: %zu artwork bytes, %zu description bytes, genres %s\n",
              image_bytes, description_bytes, genres.c_str());
  std::printf("Vapor backend %s, upstream %s. %s\n", release.installed_backend.c_str(),
              release.latest_upstream.c_str(), release.message.c_str());
  return !(image_bytes && description_bytes && !genres.empty() &&
           release.installed_backend == "0.13.0" && !release.latest_upstream.empty() &&
           release.phase != ww::BackendUpdatePhase::failed && release.phase != ww::BackendUpdatePhase::checking);
}
