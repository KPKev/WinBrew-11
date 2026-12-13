// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "homebrew/runtime_host.hpp"
#include <filesystem>
#include <utility>
#include <memory>
#include <optional>
#include <string>
#include <thread>
namespace ww::steam_integration {
class TitleRemovalHost {
 public:
  virtual ~TitleRemovalHost() = default;
  virtual std::shared_ptr<const playden::homebrew::RuntimeSnapshot> Snapshot() const = 0;
  virtual void Remove(std::uint32_t app, bool delete_saves) = 0;
};
enum class TitleRemovalState { idle, waiting, removed, failed };
class TitleRemoval {
 public:
  explicit TitleRemoval(TitleRemovalHost& host,
      std::filesystem::path games_root = "/data/wine11/wine11-games")
      : host_(host), games_root_(std::move(games_root)), thread_(std::this_thread::get_id()) {}
  bool CanBegin(std::uint32_t app, const std::string& expected_title) const;
  bool HostReady() const;
  std::optional<std::string> TitleFor(std::uint32_t app) const;
  bool Begin(std::uint32_t app, const std::string& expected_title, bool delete_saves = false);
  bool ResumeAfterRetirement(std::uint32_t app, const std::string& expected_title, bool delete_saves = false);
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
  bool CanRetryFailedRetire(std::uint32_t app, const std::string& expected_title) const;
  bool BeginRetryFailedRetire(std::uint32_t app, const std::string& expected_title);
#endif
  void Tick();
  TitleRemovalState state() const { return state_; }
  std::uint32_t app() const { return app_; }
  const std::string& title() const { return title_; }
  bool deletes_saves() const { return delete_saves_; }
  const std::string& message() const { return message_; }
 private:
  bool Start(std::uint32_t app, const std::string& title, const playden::homebrew::RuntimeSnapshot& snapshot,
             bool delete_saves);
  TitleRemovalHost& host_;
  std::filesystem::path games_root_;
  std::thread::id thread_;
  TitleRemovalState state_ = TitleRemovalState::idle;
  std::uint32_t app_ = 0; std::uint64_t before_ = 0;
  std::string title_, message_;
  bool delete_saves_ = false;
};
class PlaydenTitleRemovalHost final : public TitleRemovalHost {
 public:
  explicit PlaydenTitleRemovalHost(playden::homebrew::RuntimeHost& host) : host_(host) {}
  std::shared_ptr<const playden::homebrew::RuntimeSnapshot> Snapshot() const override;
  void Remove(std::uint32_t app, bool delete_saves) override;
 private:
  playden::homebrew::RuntimeHost& host_;
};
}
