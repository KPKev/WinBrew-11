// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.hpp"
#include "native_paths.hpp"
#include "controller.hpp"
#include "ui_adapter.hpp"
#include "guarded_runner.hpp"
#if defined(WINE11_DISABLE_UNSAFE_CANCEL)
extern "C" { [[gnu::used]] int wine11_cancel_guard_runtime_enabled = 1; }
#endif
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY)
#include "cancel_recovery_capability.hpp"
#include "cancel_cleanup_journal.hpp"
#include "cancel_registry_reconciliation.hpp"
#include "platform/random_id.h"
#include <charconv>
#endif
#include "download_tuning_store.hpp"
#include "cloud_runtime.hpp"
#include "remember_setting.hpp"
#include "artwork.hpp"
#include "backend_updates.hpp"
#include "backend_api.hpp"
#include "runtime/artifact_hash.h"
#include "steam/install_volumes.h"
#include "runtime/kit_admission.h"
#include "runtime/kit_trust.h"
#include "library/cache.h"
#include "steam/backend/auth_client.h"
#include "steam/backend/cm_client.h"
#include "steam/backend/cm_app_details.h"
#include "steam/backend/entitled_library.h"
#include "steam/backend/library_client.h"
#include "steam/backend/cdn_client.h"
#include "steam/backend/steam_install_runner.h"
#include "platform/managed_directory.h"
#include "platform/managed_file_lock.h"
#include "steam/local_session_repository.h"
#include "steam/session_vault.h"
#if defined(WINE11_EXPERIMENT_UNINSTALL)
#include "uninstall_journal.hpp"
#include "uninstall_registry.hpp"
#include "protected_uninstall.hpp"
#include "title_removal.hpp"
#include "uninstall_flow.hpp"
#include "native_title_absence.hpp"
#include "vapor_title_remover.hpp"
#if defined(WINE11_PAYLOAD_GAME_CLEANUP)
#include "vapor_game_cleanup.hpp"
#include "platform/ps5/title_remover.h"
#include <chrono>
#include <thread>
extern "C" const unsigned char vapor_game_cleaner[];
extern "C" const std::size_t vapor_game_cleaner_size;
#endif
#if defined(WINE11_OWNER_BLENDER_ONESHOT)
#include "owner_blender_request.hpp"
#include <ctime>
#endif
#if defined(WINE11_OWNER_INSPECT_ONLY)
#include "owner_blender_inspection.hpp"
#include <chrono>
#endif
#if defined(WINE11_OWNER_CLEANUP_PROBE)
#include "owner_cleanup_probe.hpp"
#endif
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
#include "owner_title_recovery.hpp"
#include <ctime>
#endif
#include "runtime/artifact_hash.h"
#include "platform/random_id.h"
#include <unistd.h>
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY)
#error "Uninstall recovery and experimental cancellation cannot share the worker yet"
#endif
#endif
#include <utility>
#include <cstdio>
#include <cstring>
namespace ww::steam_integration {
#if defined(WINE11_EXPERIMENT_UNINSTALL)
class RuntimeUninstallOperations final : public UninstallOperations {
 public:
  RuntimeUninstallOperations(Runtime& runtime, playden::homebrew::RuntimeHost& host, std::string source_root)
      : runtime_(runtime), host_(host), source_root_(std::move(source_root)) {}
  bool Pause() override { return runtime_.PauseDownloadsForRemoval(); }
  bool CancelEmpty() override { return runtime_.CancelEmptyRemoval(); }
  bool Prepare(std::uint32_t app, const std::string& title, bool reinstall, std::uint64_t account) override {
    return runtime_.PrepareRemovedGame(app, title, reinstall, account);
  }
  bool WatchesHomeRemoval() const override { return true; }
  std::optional<HomeRemovalIdentity> ScanHomeRemoval() override { return runtime_.ScanHomeRemoval(host_); }
  bool PrepareHomeRemoval(const HomeRemovalIdentity& home) override {
    return runtime_.PrepareRemovedGame(home.app, home.title, false, 0, &home);
  }
  bool VerifyTitle(const TitleRemoval& title) override { return VerifyNativeTitleAbsent(host_, title.title(), source_root_) == TitleObservation::absent; }
  bool RecordTitle(const TitleRemoval& title) override { return runtime_.RecordTitleRemoved(title); }
  bool Retire() override { return runtime_.RetireRemovedGame(); }
  bool Reconcile() override { return runtime_.ReconcileRemovedGame(); }
  bool Cleanup() override { return runtime_.CleanupRemovedGame(); }
  UninstallJournal::Entry Recovery() override { return runtime_.CurrentRemoval(); }
  bool RecoverTitle() override { return runtime_.RecordRecoveredTitleAbsent(host_); }
  bool RecoverWork() override { return runtime_.RecoverRemovedGame(); }
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
  bool ClaimOwnerRetireRecovery(const UninstallJournal::Entry& entry) override { return runtime_.ClaimOwnerRetireRecovery(entry); }
#endif
  UninstallFinish Finish(bool reinstall, std::uint64_t account) override {
    return reinstall ? runtime_.FinishReinstalledGame(account)
                     : runtime_.FinishRemovedGame() ? UninstallFinish::complete : UninstallFinish::failed;
  }
 private:
  Runtime& runtime_;
  playden::homebrew::RuntimeHost& host_;
  const std::string source_root_;
};
#endif
class Runtime::Impl {
 public:
  Impl(std::string root, std::string ca, bool persist)
      : private_root(root), ca_bundle(ca), storage(root), vault(persist), auth_sessions(root, {}, &vault),
        library_sessions(root, {}, &vault), details_sessions(root, {}, &vault), info_sessions(root, {}, &vault),
        remember(persist, [this](bool value) {
          const auto uid = playden::ps5::HoldEffectiveUid();
          return auth_sessions.SetPersist(value).ok();
        }),
        shared(playden::steam::MakeCmSharedSession()),
        auth_cm(ca, storage), library_cm(ca, storage), details_cm(ca, storage), info_cm(ca, storage), auth(ca), owned(ca),
        entitled(owned, library_cm), details_source(details_cm), info_source(info_cm), cache(storage),
        auth_service(auth, auth_sessions), library_service(entitled, library_sessions, &cache),
        details_service(details_source, details_sessions), info_service(info_source, info_sessions), controller(auth_service, library_service),
        launch_details(details_service), artwork(ca, [] { return std::chrono::steady_clock::now(); }, {
          [this](const std::string& key, std::size_t maximum) {
            const auto uid = playden::ps5::HoldEffectiveUid();
            auto bytes = storage.Read(key, maximum);
            return bytes.ok() ? std::move(bytes.value()) : playden::Bytes{};
          },
          [this](const std::string& key, const playden::Bytes& bytes) {
            const auto uid = playden::ps5::HoldEffectiveUid();
            if (storage.EnsureRootDirectory().ok()) (void)storage.WriteAtomic(key, bytes);
          },
          [this](const std::string& key) {
            const auto uid = playden::ps5::HoldEffectiveUid();
            (void)storage.Remove(key);
          }
        }), ui(controller) {
    auth_cm.SetOwner("wine11-auth");
    library_cm.SetOwner("wine11-library");
    details_cm.SetOwner("wine11-details");
    info_cm.SetOwner("wine11-game-info");
    auth_cm.SetSharedSession(shared);
    library_cm.SetSharedSession(shared);
    details_cm.SetSharedSession(shared);
    info_cm.SetSharedSession(shared);
    entitled.SetLicensedDepots(&licensed);
#if WW_PLAYDEN_BACKEND_011
    entitled.SetAppNameStorage(&storage);
    // New PICS replies can contain hashes only; enable the verified HTTPS fallback.
    entitled.SetFamilyDiagnostics(ca, {});
#endif
    details_source.SetLicensedDepots(&licensed);
    info_source.SetLicensedDepots(&licensed);
    ui.attach_launch_details(&launch_details);
    ui.attach_artwork(&artwork);
    ui.attach_game_details(&info_service);
    auth.SetMachineId([this] {
      return playden::steam::MakeDeviceIdentity(playden::steam::LoadOrCreateDeviceSeed(storage)).machine_id;
    });
    auth.SetCmRenewal([this](const playden::StoredSession& session, const std::atomic<bool>& cancel) {
      return playden::steam::RenewThroughCm(auth_cm, session, cancel);
    });
    ui.attach_remember(&remember);
    if (persist) controller.Restore();
    else controller.SignOut();
  }
  // Declaration order is also the reverse shutdown order: workers stop before
  // their backends, shared session, credential vault and storage are destroyed.
  struct DownloadServices {
#if defined(WINE11_DURABLE_CANCEL_QUIESCE)
    static std::uint64_t RandomOperationPart() {
      const auto uuid = playden::RandomUuid();
      if (!uuid) return 0;
      std::string digits;
      for (const char c : *uuid) if (c != '-') digits.push_back(c);
      if (digits.size() != 32) return 0;
      std::uint64_t value = 0;
      const auto parsed = std::from_chars(digits.data(), digits.data() + 16, value, 16);
      return parsed.ec == std::errc{} && parsed.ptr == digits.data() + 16 ? value : 0;
    }
    bool PrepareCancellation(playden::GameId id) {
      const auto app = id.steam_app();
      const auto operation = RandomOperationPart(), nonce = RandomOperationPart();
      CancelTargetEvidence target;
      if (!app || !operation || !nonce || !recovery.Valid() ||
          !InspectCancelTarget(directory, lease, *app, nonce, target)) return false;
      if (!recovery_journal.Prepare(*app, operation, target)) {
        const auto existing = recovery_journal.Read();
        if (existing.state != CancelCleanupJournal::State::prepared || existing.app != *app ||
            existing.operation != operation || existing.target.nonce != nonce) return false;
      }
      // A failed marker sync may still leave a complete marker. Binding
      // independently revalidates and syncs it; incomplete markers fail closed.
      (void)recovery_journal.CaptureMarker(*app, operation);
      if (recovery_journal.BindMarker(*app, operation)) return true;
      const auto existing = recovery_journal.Read();
      return existing.state == CancelCleanupJournal::State::intent && existing.app == *app &&
          existing.operation == operation && existing.target.nonce == nonce;
    }
#endif
    static playden::steam::SteamInstallRunner& ConfigureRunner(playden::steam::SteamInstallRunner& runner, const std::string& root) {
      const auto setting = root + "/vapor-download-slots-v2.txt";
      const auto logfile = root + "/vapor-download-tuning.log";
      runner.SetTuning([setting] {
        playden::steam::DownloadTuning tuning; tuning.slots = ReadTunedSlots(setting); return tuning;
      });
      runner.SetLog([setting, logfile](std::uint32_t app, const char* step, const char* category, const char*) {
        RecordTuning(setting, logfile, app, step, category);
      });
      return runner;
    }
    static std::unique_ptr<playden::steam::CmClient> MakeCm(Impl& parent) {
      auto cm = std::make_unique<playden::steam::CmClient>(parent.ca_bundle, parent.storage);
      cm->SetOwner("wine11-install"); cm->SetSharedSession(parent.shared);
      return cm;
    }
    DownloadServices(playden::platform::ManagedDirectory&& directory_arg,
                     playden::platform::ManagedFileLock&& lease_arg,
                     Impl& parent
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY) || defined(WINE11_EXPERIMENT_UNINSTALL)
                     , const playden::platform::ManagedDirectory& state, const playden::platform::ManagedFileLock& state_lease
#endif
#if defined(WINE11_EXPERIMENT_UNINSTALL)
                     , bool portable
#endif
                     )
        : directory(std::move(directory_arg)), lease(std::move(lease_arg)),
          sessions(parent.private_root, {}, &parent.vault), cm(MakeCm(parent)),
          cdn(parent.ca_bundle), runner(sessions, *cm, cdn), guarded(directory, lease, ConfigureRunner(runner, parent.private_root), &traffic, [&parent] { return parent.controller.DownloadsReady(); }),
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY)
          recovery(state, state_lease), recovery_journal(state, state_lease, directory, lease),
          service({{playden::Store::kSteam, &guarded}}, {{"internal", "Console storage", directory.path().string(), true}},
                  [this] {
                    if (recovery.Valid()) {
                      const auto entry = recovery_journal.Read();
                      if (entry.state == CancelCleanupJournal::State::intent)
                        (void)ReconcileCanceledQueueBeforeScan(recovery_journal, directory, lease);
                    }
                    // Reconciliation and deletion are not implemented: remain blocked.
                    return false;
                  }
#if defined(WINE11_DURABLE_CANCEL_QUIESCE)
                  , [this](playden::GameId id) { return PrepareCancellation(std::move(id)); }
#endif
                  ), coordinator(service, &traffic) {}
#elif defined(WINE11_EXPERIMENT_UNINSTALL)
          uninstall_journal(state, state_lease, directory, lease), private_state(state), private_lease(state_lease),
          portable_storage(portable) {
      if (uninstall_journal.Read().phase == UninstallJournal::Phase::absent) StartService();
    }
#else
          service(guarded, directory.path().string()), coordinator(service, &traffic) {}
#endif
    playden::platform::ManagedDirectory directory;
    playden::platform::ManagedFileLock lease;
    playden::LocalSessionRepository sessions;
    std::unique_ptr<playden::steam::CmClient> cm;
    playden::steam::CdnClient cdn;
    playden::steam::SteamInstallRunner runner;
    traffic::Registry traffic;
    GuardedInstallRunner guarded;
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY)
    CancelRecoveryCapability recovery;
    CancelCleanupJournal recovery_journal;
#endif
#if defined(WINE11_EXPERIMENT_UNINSTALL)
    UninstallJournal uninstall_journal;
    const playden::platform::ManagedDirectory& private_state;
    const playden::platform::ManagedFileLock& private_lease;
    const bool portable_storage;
    std::string TitleSourceRoot() const {
      return portable_storage ? (directory.path().parent_path().parent_path() / "homebrew").string()
                              : "/data/homebrew";
    }
    ProtectedState GameLocation(const UninstallTarget& target) const {
      if (!portable_storage) return InspectProtectedGame(directory, lease, "/data/wine11", target);
      switch (InspectQuarantine(directory, lease, target)) {
        case QuarantineState::original: return ProtectedState::original;
        case QuarantineState::moved: return ProtectedState::retired;
        case QuarantineState::removed: return ProtectedState::removed;
        case QuarantineState::blocked: return ProtectedState::blocked;
      }
      return ProtectedState::blocked;
    }
    std::unique_ptr<playden::installs::InstallService> service;
    std::unique_ptr<DownloadCoordinator> coordinator;
    std::optional<playden::installs::InstallSnapshot> maintenance_snapshot;
    void StartService() {
      service = std::make_unique<playden::installs::InstallService>(guarded, directory.path().string());
      coordinator = std::make_unique<DownloadCoordinator>(*service, &traffic);
    }
#else
    playden::installs::InstallService service;
    DownloadCoordinator coordinator;
#endif
  };
  std::string private_root, ca_bundle;
  std::shared_ptr<BackendUpdates> backend_updates;
  playden::Storage storage;
  playden::SessionVault vault;
  playden::LocalSessionRepository auth_sessions, library_sessions, details_sessions, info_sessions;
  RememberSetting remember;
  std::shared_ptr<playden::steam::CmSharedSession> shared;
  playden::steam::CmClient auth_cm, library_cm, details_cm, info_cm;
  playden::steam::AuthClient auth;
  playden::steam::LibraryClient owned;
  playden::steam::LicensedDepots licensed;
  playden::steam::EntitledLibraryBackend entitled;
  playden::steam::CmAppDetailsSource details_source;
  playden::steam::CmAppDetailsSource info_source;
  playden::LibraryCache cache;
  playden::steam::SteamService auth_service;
  playden::LibraryService library_service;
  playden::steam::AppDetailsService details_service;
  playden::steam::AppDetailsService info_service;
  Controller controller;
  LaunchDetails launch_details;
  ArtworkService artwork;
  UiAdapter ui;
  std::unique_ptr<CloudRuntime> cloud;
  // Destroy download services before the UI, session vault and shared CM.
  std::unique_ptr<DownloadServices> downloads;
#if defined(WINE11_EXPERIMENT_UNINSTALL)
  std::unique_ptr<PlaydenTitleRemovalHost> title_removal_host;
  std::unique_ptr<TitleRemoval> title_removal;
  std::unique_ptr<RuntimeUninstallOperations> uninstall_operations;
  std::unique_ptr<UninstallFlow> uninstall_flow;
  std::size_t home_scan_cursor = 0;
  std::optional<HomeRemovalIdentity> suspected_home_removal;
#endif
};
Runtime::Runtime(std::string root, std::string ca, bool persist)
    : impl_(std::make_unique<Impl>(std::move(root), std::move(ca), persist)) {}
Runtime::~Runtime() = default;
std::shared_ptr<BackendUpdates> CreateNativeBackendUpdates(const std::string& ca_bundle,
    std::function<void(const std::string&)> log) {
  playden::update::UpdateConfig config;
  config.latest_release_url = "https://api.github.com/repos/KPKev/WinBrew-11/releases/latest";
  config.releases_page = "https://github.com/KPKev/WinBrew-11/releases";
  config.title_id = "PPSA77382";
  config.installed_root = "/data/homebrew/PPSA77382";
  // Keep large staged packages on the same data volume as the app and kits.
  config.work_root = "/data/wine11/self-update/PPSA77382";
  config.kits_root = "/data/wine11/kits";
  config.appmeta_root = "/user/appmeta/PPSA77382";
  config.registered_app_root = "/user/app/PPSA77382";
  const auto installed_version = InstalledVaporVersion(config.installed_root);
  if (!installed_version) return {};
  config.current = *installed_version;
  config.fetch = [ca = ca_bundle](const playden::steam::HttpRequest& request, const std::atomic<bool>& cancel) {
    playden::steam::HttpClient http(ca);
    return http.Perform(request, cancel);
  };
  config.hash_file = [](const std::string& path) { return playden::runtime::HashArtifactFile(path); };
  config.verify_kit = [](const std::string& path) -> std::optional<std::string> {
    const auto result = playden::runtime::VerifyInstalledKit(path, playden::runtime::DevelopmentKitAdmission());
    return result.status == playden::runtime::KitManifestStatus::kVerified
        ? std::optional<std::string>(result.manifest_sha256) : std::nullopt;
  };
  config.log = log;
  config.as_root = [log](const std::function<bool()>& work) {
    if (log) log("update credentials entering");
    const bool result = playden::ps5::WithRoot(work);
    if (log) log("update credentials returned");
    return result;
  };
  config.free_bytes = [](const std::string& path) -> std::optional<std::uint64_t> {
    const auto space = playden::steam::QueryVolumeSpace(path, playden::steam::kConsoleSystemReserve);
    return space ? std::optional<std::uint64_t>(space->free_bytes) : std::nullopt;
  };
  auto updates = std::make_shared<BackendUpdates>(std::move(config), WW_PLAYDEN_BACKEND_VERSION);
  // UpdateService::Start may raise the process UID to recover/confirm a swap.
  // The caller must run this before constructing account/download workers.
  updates->Start();
  return updates;
}
std::shared_ptr<BackendUpdates> CreatePortableBackendUpdates(const std::string& ca_bundle, const std::string& state_root) {
  auto fetch = [ca_bundle](const playden::steam::HttpRequest& request, const std::atomic<bool>& cancel) {
    playden::steam::HttpClient http(ca_bundle);
    return http.Perform(request, cancel);
  };
#ifdef PLAYDEN_BUNDLED_APP_UPDATE
  const std::filesystem::path state(state_root);
  if (!state.is_absolute() || state.filename() != "app-state" || state.parent_path().filename() != "userdata") return {};
  const auto root = state.parent_path().parent_path();
  const auto current = InstalledVaporVersion(root.string());
  if (!current) return {};
  playden::update::UpdateConfig config;
  config.bundled_app = true;
  config.free_bytes = [](const std::string& path) -> std::optional<std::uint64_t> {
    const auto space = playden::steam::QueryVolumeSpace(path, playden::steam::kConsoleSystemReserve);
    return space ? std::optional<std::uint64_t>(space->free_bytes) : std::nullopt;
  };
  config.latest_release_url = "https://api.github.com/repos/KPKev/WinBrew-11/releases/latest";
  config.releases_page = "https://github.com/KPKev/WinBrew-11/releases";
  config.title_id = "PPSA77382";
  config.installed_root = root.string();
  config.work_root = (state / "vapor-updates").string();
  config.kits_root = config.work_root + "/separate-kits";
  config.current = *current;
  config.fetch = std::move(fetch);
  config.hash_file = [](const std::string& path) { return playden::runtime::HashArtifactFile(path); };
  config.verify_kit = [](const std::string& path) -> std::optional<std::string> {
    const auto kit = playden::runtime::VerifyInstalledKit(path, playden::runtime::DevelopmentKitAdmission());
    if (kit.status != playden::runtime::KitManifestStatus::kVerified) return {};
    return kit.manifest_sha256;
  };
  auto updates = std::make_shared<BackendUpdates>(std::move(config), WW_PLAYDEN_BACKEND_VERSION);
#else
  (void)state_root;
  auto updates = std::make_shared<BackendUpdates>(std::move(fetch), WW_PLAYDEN_BACKEND_VERSION);
#endif
  updates->Start();
  return updates;
}
void Runtime::AttachBackendUpdates(std::shared_ptr<BackendUpdates> updates) {
  impl_->backend_updates = std::move(updates);
  impl_->ui.attach_backend_updates(impl_->backend_updates);
}
Controller& Runtime::controller() { return impl_->controller; }
ww::SteamUi& Runtime::ui() { return impl_->ui; }
bool Runtime::AttachReadyLaunch(ReadyLaunch* launch) { return impl_->ui.attach_ready_launch(launch); }
bool Runtime::AttachPreparation(Preparation* preparation) { return impl_->ui.attach_preparation(preparation); }
bool Runtime::AttachGameRuntime(ReadyLaunch* launch, Preparation* preparation) { return impl_->ui.attach_game_runtime(launch, preparation); }
bool Runtime::AttachControls(ControllerLayoutStore* store, std::function<void(std::uint32_t)> apply) {
  return impl_->ui.attach_controls(store, std::move(apply));
}
CloudPreflight* Runtime::EnableCloud() {
  if (!impl_->cloud)
    impl_->cloud = std::make_unique<CloudRuntime>(impl_->private_root, impl_->ca_bundle,
                                                  impl_->storage, impl_->vault, impl_->shared);
  auto* preflight = &impl_->cloud->preflight();
  return impl_->ui.attach_cloud_preflight(preflight) ? preflight : nullptr;
}
bool Runtime::EnableDownloads(playden::platform::ManagedDirectory&& directory
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY) || defined(WINE11_EXPERIMENT_UNINSTALL)
    , const playden::platform::ManagedDirectory& state, const playden::platform::ManagedFileLock& state_lease
#endif
#if defined(WINE11_EXPERIMENT_UNINSTALL)
    , bool portable_storage
#endif
    ) {
  using playden::platform::DirectoryPolicy;
  using playden::platform::LockMode;
  using playden::platform::ManagedFileLock;
  if (impl_->downloads || impl_->ui.downloads_attached() || directory.policy() != DirectoryPolicy::kPrivate ||
      !directory.path().is_absolute() || directory.path().filename() != "wine11-games" ||
      !directory.Validate()) return false;
#if defined(WINE11_EXPERIMENT_UNINSTALL)
  if (portable_storage && directory.path() != state.path() / kPortableGamesRelative) return false;
#endif
  auto lease = ManagedFileLock::Acquire(directory, "wine11-install.lock", LockMode::kPublisher);
  if (!lease || !lease->Validate(directory, "wine11-install.lock")) return false;
  impl_->downloads = std::make_unique<Impl::DownloadServices>(std::move(directory), std::move(*lease), *impl_
#if defined(WINE11_CANCEL_CLEANUP_OVERLAY) || defined(WINE11_EXPERIMENT_UNINSTALL)
      , state, state_lease
#endif
#if defined(WINE11_EXPERIMENT_UNINSTALL)
      , portable_storage
#endif
  );
#if defined(WINE11_EXPERIMENT_UNINSTALL)
  return impl_->downloads->coordinator ? impl_->ui.attach_downloads(impl_->downloads->coordinator.get())
                                       : impl_->ui.begin_download_recovery();
#else
  return impl_->ui.attach_downloads(&impl_->downloads->coordinator);
#endif
}
#if defined(WINE11_EXPERIMENT_UNINSTALL)
bool Runtime::AttachGameRemoval(playden::homebrew::RuntimeHost& host) {
  if (impl_->uninstall_flow || !impl_->downloads) {
    impl_->ui.uninstall_unavailable("Removal downloads service unavailable"); return false;
  }
  std::string reason;
  if (!impl_->downloads->portable_storage && !VerifyVaporTitleRemover(kVaporTitleRemoverPath, &reason)) {
    impl_->ui.uninstall_unavailable(reason); return false;
  }
  impl_->title_removal_host = std::make_unique<PlaydenTitleRemovalHost>(host);
  impl_->title_removal = std::make_unique<TitleRemoval>(*impl_->title_removal_host, impl_->downloads->directory.path());
  impl_->uninstall_operations = std::make_unique<RuntimeUninstallOperations>(*this, host,
      impl_->downloads->TitleSourceRoot());
  impl_->uninstall_flow = std::make_unique<UninstallFlow>(*impl_->uninstall_operations, *impl_->title_removal);
  if (!impl_->ui.attach_uninstall(impl_->uninstall_flow.get())) {
    impl_->ui.uninstall_unavailable("Removal controls could not attach"); return false;
  }
#if defined(PLAYDEN_RUNTIME_PORTABLE_NAMESPACE)
  if (impl_->downloads->portable_storage) {
    impl_->ui.attach_winbrew_removal([&host] {
      const auto state = host.Shared();
      return state ? WinBrewRemovalStatus{true, state->portable_removal_pending,
                                         state->portable_removal_ready, state->portable_removal_error}
                   : WinBrewRemovalStatus{};
    }, [this, &host] {
      auto& downloads = *impl_->downloads;
      if (downloads.uninstall_journal.Read().phase != UninstallJournal::Phase::absent) return false;
      const bool already_paused = !downloads.coordinator && !downloads.service;
      if (!already_paused && !PauseDownloadsForRemoval()) return false;
      if (host.PreparePortableRemoval()) return true;
      if (!already_paused) (void)CancelEmptyRemoval();
      return false;
    });
  }
#endif
#if defined(WINE11_OWNER_BLENDER_ONESHOT)
  auto* downloads = impl_->downloads.get();
  impl_->ui.arm_owner_blender_request([downloads] {
    if (!downloads || downloads->uninstall_journal.Read().phase != UninstallJournal::Phase::absent)
      return OwnerBlenderClaim::rejected;
    return ClaimOwnerBlenderRequest(downloads->directory, downloads->lease, std::time(nullptr));
  });
#endif
#if defined(WINE11_OWNER_INSPECT_ONLY)
  auto* inspected_downloads = impl_->downloads.get();
  const auto inspection_started = std::chrono::steady_clock::now();
  impl_->ui.arm_owner_blender_inspection([this, inspected_downloads, &host, inspection_started] {
    if (!inspected_downloads) return true;
    const auto snapshot = host.Shared();
    const bool timed_out = std::chrono::steady_clock::now() - inspection_started > std::chrono::seconds(15);
    if (!snapshot || ((snapshot->status == playden::homebrew::RuntimeHostStatus::kStarting || !snapshot->installs_known) && !timed_out))
      return false;
    const bool ready = inspected_downloads->coordinator && inspected_downloads->coordinator->MaintenanceReady();
    if (inspected_downloads->coordinator && !ready && !timed_out) return false;
    std::optional<playden::installs::InstallSnapshot> installs;
    if (inspected_downloads->coordinator) installs = inspected_downloads->coordinator->Snapshot();
    (void)WriteOwnerBlenderInspection(inspected_downloads->directory, inspected_downloads->lease,
        inspected_downloads->uninstall_journal, impl_->storage, *snapshot,
        installs ? &*installs : nullptr, ready);
#if defined(WINE11_OWNER_CLEANUP_PROBE)
    if (inspected_downloads->uninstall_journal.Read().phase == UninstallJournal::Phase::absent && ready &&
        PauseDownloadsForRemoval()) {
      (void)RunOwnerCleanupProbe(inspected_downloads->directory, inspected_downloads->lease, "/data/wine11");
      (void)CancelEmptyRemoval();
    }
#endif
    return true;
  });
#endif
  return true;
}
bool Runtime::PauseDownloadsForRemoval() {
  auto* d = impl_->downloads.get();
  if (!d || !d->coordinator || !d->service || !d->coordinator->FreezeForMaintenance()) return false;
  d->maintenance_snapshot = d->coordinator->Snapshot();
  if (!impl_->ui.detach_downloads_for_maintenance()) { d->coordinator->ThawAfterMaintenance(); return false; }
  d->coordinator.reset(); // stop the snapshot worker before its service
  d->service.reset();     // joins the already-idle install worker
  return true;
}
bool Runtime::CancelEmptyRemoval() {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service || d->uninstall_journal.Read().phase != UninstallJournal::Phase::absent) return false;
  d->StartService();
  return d->coordinator && impl_->ui.finish_download_maintenance(d->coordinator.get());
}
namespace {
std::string HomeReceiptName(std::uint32_t app) { return "vapor-home-" + std::to_string(app) + ".v1"; }

playden::Bytes HomeReceipt(const HomeRemovalIdentity& identity) {
  const auto text = HomeRegistrationReceipt(identity.title, identity.device, identity.inode, identity.source_root);
  return {text.begin(), text.end()};
}
}  // namespace
std::optional<HomeRemovalIdentity> Runtime::ScanHomeRemoval(playden::homebrew::RuntimeHost& host) {
  auto* d = impl_->downloads.get();
  const auto state = host.Shared();
  if (!d || !state || state->status != playden::homebrew::RuntimeHostStatus::kReady ||
      !state->installs_known || state->removing_app || state->installs.empty()) {
    impl_->suspected_home_removal.reset();
    return {};
  }
  const auto& record = state->installs[impl_->home_scan_cursor % state->installs.size()];
  const auto app = record.game.steam_app();
  const auto scan_next = [&] {
    impl_->suspected_home_removal.reset();
    ++impl_->home_scan_cursor;
  };
  if (!app || *app != record.runtime_number || !IsVaporTitleId(record.title_id) ||
      record.state != playden::runtime::PreparationState::kReady || record.moving || record.republish_pending ||
      record.awaiting_registration || record.recovery_pending ||
      record.install_path != (d->directory.path() / std::to_string(*app)).string()) {
    scan_next();
    return {};
  }
  HomeRemovalIdentity identity{*app, record.title_id};
  if (d->portable_storage) identity.source_root = d->TitleSourceRoot();
  {
    const auto uid = playden::ps5::HoldEffectiveUid();
    struct stat root{};
    if (!d->directory.Validate() || !d->lease.Validate(d->directory, "wine11-install.lock") ||
        !d->directory.InspectChild(std::to_string(*app), &root) || !S_ISDIR(root.st_mode) || root.st_uid != geteuid()) {
      scan_next();
      return {};
    }
    identity.device = static_cast<std::uint64_t>(root.st_dev);
    identity.inode = static_cast<std::uint64_t>(root.st_ino);
  }
  const auto observed = ObserveNativeHomeTitle(record.title_id, d->TitleSourceRoot());
  const auto uid = playden::ps5::HoldEffectiveUid();
  const auto name = HomeReceiptName(*app);
  const auto expected = HomeReceipt(identity);
  const auto receipt = impl_->storage.ReadDurable(name, 1024);
  const bool matches = receipt.ok() && receipt.value() == expected;
  if (observed == TitleObservation::present && !matches) {
    (void)impl_->storage.WriteDurable(name, expected);
  } else if (observed == TitleObservation::absent && matches) {
    if (impl_->suspected_home_removal == identity) {
      scan_next();
      return identity;
    }
    impl_->suspected_home_removal = identity;
    return {};
  }
  scan_next();
  return {};
}
bool Runtime::PrepareRemovedGame(std::uint32_t app, const std::string& title, bool reinstall, std::uint64_t account,
                                 const HomeRemovalIdentity* home) {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service || !d->maintenance_snapshot || !app || (reinstall && !account)) return false;
  const auto uid = playden::ps5::HoldEffectiveUid();
  const auto id = playden::GameId::Steam(app); unsigned matches = 0;
  for (const auto& game : d->maintenance_snapshot->installed) {
    if (game.id == id && game.available && game.volume_id == "internal" &&
        game.root == (d->directory.path() / std::to_string(app)).string()) ++matches;
  }
  for (const auto& job : d->maintenance_snapshot->jobs)
    if (job.state != playden::installs::InstallJobState::kPaused || job.id == id) return false;
  if (matches != 1 || !d->maintenance_snapshot->uninstalling.empty() ||
      !d->directory.Validate() || !d->lease.Validate(d->directory, "wine11-install.lock")) return false;
  struct stat info{};
  if (!d->directory.InspectChild(std::to_string(app), &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid()) return false;
  if (home && (home->app != app || home->title != title || home->device != static_cast<std::uint64_t>(info.st_dev) ||
      home->inode != static_cast<std::uint64_t>(info.st_ino) ||
      home->source_root != (d->portable_storage ? d->TitleSourceRoot() : std::string{}))) return false;
  const auto operation = playden::RandomUuid();
  const auto bytes = ReadInstalledRegistry(d->directory, d->lease);
  if (!operation || !bytes) return false;
  UninstallJournal::Entry entry;
  entry.phase = UninstallJournal::Phase::intent; entry.app = app; entry.operation = *operation;
  entry.root_device = info.st_dev; entry.root_inode = info.st_ino; entry.title = title;
  entry.reinstall = reinstall; entry.account = account; entry.home_delete = home != nullptr;
  entry.registry_before = *bytes;
  return d->uninstall_journal.Begin(entry);
}
bool Runtime::RecordTitleRemoved(const TitleRemoval& removal) {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service || removal.state() != TitleRemovalState::removed) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::intent || entry.app != removal.app() || entry.title != removal.title() ||
      entry.home_delete != removal.deletes_saves()) return false;
  return d->uninstall_journal.Advance(entry, UninstallJournal::Phase::title_removed);
}
bool Runtime::RetireRemovedGame() {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::title_removed) return false;
  const UninstallTarget target{entry.app, entry.operation, entry.root_device, entry.root_inode};
  auto state = d->GameLocation(target);
  if (d->portable_storage && state != ProtectedState::retired) {
    state = QuarantineInstalled(d->directory, d->lease, target) == QuarantineState::moved
        ? ProtectedState::retired : ProtectedState::blocked;
  } else if (state == ProtectedState::original) {
    state = RetireProtectedGame(d->directory, d->lease, "/data/wine11", target);
  }
  if (state != ProtectedState::retired) return false;
  return d->uninstall_journal.Advance(entry, UninstallJournal::Phase::game_retired);
}
bool Runtime::ReconcileRemovedGame() {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::game_retired) return false;
  const UninstallTarget target{entry.app, entry.operation, entry.root_device, entry.root_inode};
  if (d->GameLocation(target) != ProtectedState::retired) return false;
  const auto plan = PlanInstalledRegistryRow(entry.app, entry.registry_before);
  if (!plan) return false;
  const auto result = RemoveInstalledRegistryRow(d->directory, d->lease, *plan);
  if (result != RegistryRemoval::removed && result != RegistryRemoval::already_absent) return false;
  return d->uninstall_journal.Advance(entry, UninstallJournal::Phase::registry_removed);
}
bool Runtime::CleanupRemovedGame() {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::registry_removed) return false;
  const UninstallTarget target{entry.app, entry.operation, entry.root_device, entry.root_inode};
  auto state = d->GameLocation(target);
  if (d->portable_storage) {
    if (state == ProtectedState::retired &&
        RemoveQuarantined(d->directory, d->lease, target) == QuarantineState::removed)
      state = ProtectedState::removed;
  } else {
#if defined(WINE11_PAYLOAD_GAME_CLEANUP)
  const auto valid = [&] {
    const auto now = d->uninstall_journal.Read();
    return !d->coordinator && !d->service && now.phase == UninstallJournal::Phase::registry_removed &&
        now.app == entry.app && now.operation == entry.operation && now.root_device == entry.root_device &&
        now.root_inode == entry.root_inode && now.title == entry.title && now.reinstall == entry.reinstall &&
        now.account == entry.account && now.home_delete == entry.home_delete && now.registry_before == entry.registry_before;
  };
  const auto observed = [&] { return d->GameLocation(target); };
  const auto dispatch = [] {
    if (vapor_game_cleaner_size < 4 || vapor_game_cleaner_size > 4 * 1024 * 1024) return false;
    const std::string elf(reinterpret_cast<const char*>(vapor_game_cleaner), vapor_game_cleaner_size);
    const auto hash = playden::runtime::HashArtifactBytes(elf);
    if (!hash || *hash != "0de8cbe5441aba99859af79857c50a8fad897c0e4cfee5511b1654266aaa3ea2") return false;
    std::string error; return playden::ps5::SendToPayloadLoader(elf, &error);
  };
  const auto wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds(250)); };
  const vapor_cleaner::Request request{entry.app, entry.operation, entry.root_device, entry.root_inode, entry.title};
  if (state == ProtectedState::blocked ||
      RunGameCleanupHelper(d->directory, d->lease, request, valid, observed, dispatch, wait, 480) != CleanerState::complete) return false;
  state = observed();
#else
  if (state == ProtectedState::retired) state = RemoveProtectedGame(d->directory, d->lease, "/data/wine11", target);
#endif
  }
  if (state != ProtectedState::removed ||
      (entry.home_delete && !RemoveLocalCloudCache(d->private_state, d->private_lease, entry.app))) return false;
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
  if (entry.app == 365670 && entry.title == "FAKE78008" && !entry.reinstall &&
      !CleanupOwnerTitleQuarantine(d->directory, d->lease, BlenderOwnerTitleRecovery())) return false;
#endif
  const auto uid = playden::ps5::HoldEffectiveUid();
  const auto receipt = impl_->storage.RemoveDurable(HomeReceiptName(entry.app));
  if (!receipt.ok() && receipt.error() != playden::StorageError::kNotFound) return false;
  return d->uninstall_journal.Advance(entry, UninstallJournal::Phase::quarantine_removed);
}
UninstallJournal::Entry Runtime::CurrentRemoval() const {
  const auto* d = impl_->downloads.get();
  return d && !d->coordinator && !d->service ? d->uninstall_journal.Read() : UninstallJournal::Entry{};
}
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
bool Runtime::ClaimOwnerRetireRecovery(const UninstallJournal::Entry& expected) {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto live = d->uninstall_journal.Read();
  if (live.phase != expected.phase || live.app != expected.app || live.title != expected.title ||
      live.operation != expected.operation || live.root_device != expected.root_device ||
      live.root_inode != expected.root_inode || live.reinstall != expected.reinstall ||
      live.account != expected.account || live.home_delete != expected.home_delete ||
      live.registry_before != expected.registry_before) return false;
  struct stat game{};
  if (!d->directory.InspectChild("365670", &game) || !S_ISDIR(game.st_mode) || game.st_uid != geteuid() ||
      static_cast<std::uint64_t>(game.st_dev) != live.root_device ||
      static_cast<std::uint64_t>(game.st_ino) != live.root_inode) return false;
  return ClaimOwnerTitleRecovery(d->directory, d->lease, live, BlenderOwnerTitleRecovery(), std::time(nullptr));
}
#endif
bool Runtime::RecordRecoveredTitleAbsent(playden::homebrew::RuntimeHost& host) {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::intent ||
      VerifyNativeTitleAbsent(host, entry.title, d->TitleSourceRoot()) != TitleObservation::absent) return false;
  return d->uninstall_journal.Advance(entry, UninstallJournal::Phase::title_removed);
}
bool Runtime::RecoverRemovedGame() {
  for (int step = 0; step < 4; ++step) {
    const auto entry = CurrentRemoval();
    if (entry.phase == UninstallJournal::Phase::title_removed) { if (!RetireRemovedGame()) return false; }
    else if (entry.phase == UninstallJournal::Phase::game_retired) { if (!ReconcileRemovedGame()) return false; }
    else if (entry.phase == UninstallJournal::Phase::registry_removed) { if (!CleanupRemovedGame()) return false; }
    else return entry.phase == UninstallJournal::Phase::quarantine_removed ||
                entry.phase == UninstallJournal::Phase::queue_intent || entry.phase == UninstallJournal::Phase::download_queued;
  }
  return false;
}
bool Runtime::FinishRemovedGame() {
  auto* d = impl_->downloads.get();
  if (!d || d->coordinator || d->service) return false;
  const auto entry = d->uninstall_journal.Read();
  if (entry.phase != UninstallJournal::Phase::quarantine_removed || entry.reinstall) return false;
  const UninstallTarget target{entry.app, entry.operation, entry.root_device, entry.root_inode};
  if (d->GameLocation(target) != ProtectedState::removed) return false;
#if defined(WINE11_OWNER_RETIRE_RECOVERY)
  if (entry.app == 365670 && entry.title == "FAKE78008" &&
      !OwnerTitleQuarantineAbsent(d->directory, d->lease, BlenderOwnerTitleRecovery())) return false;
#endif
  const auto plan = PlanInstalledRegistryRow(entry.app, entry.registry_before);
  if (!plan || RemoveInstalledRegistryRow(d->directory, d->lease, *plan) != RegistryRemoval::already_absent ||
      !d->uninstall_journal.Clear(entry)) return false;
  d->StartService();
  return d->coordinator && impl_->ui.finish_download_maintenance(d->coordinator.get());
}
UninstallFinish Runtime::FinishReinstalledGame(std::uint64_t account) {
  auto* d = impl_->downloads.get();
  if (!d || !account) return UninstallFinish::failed;
  auto entry = d->uninstall_journal.Read();
  if (!entry.reinstall || entry.account != account ||
      (entry.phase != UninstallJournal::Phase::quarantine_removed && entry.phase != UninstallJournal::Phase::queue_intent &&
       entry.phase != UninstallJournal::Phase::download_queued)) return UninstallFinish::failed;
  const auto& view = impl_->controller.view();
  if (view.account != AccountState::online || view.account_id != account || view.library != LibraryState::ready) {
    impl_->ui.allow_download_recovery_signin();
    return UninstallFinish::pending;
  }
  bool owned = false;
  for (const auto& game : view.games) if (game.id == playden::GameId::Steam(entry.app)) owned = true;
  if (!owned) return UninstallFinish::failed;
  const auto plan = PlanInstalledRegistryRow(entry.app, entry.registry_before);
  if (!plan) return UninstallFinish::failed;
  if (entry.phase == UninstallJournal::Phase::quarantine_removed) {
    const UninstallTarget target{entry.app, entry.operation, entry.root_device, entry.root_inode};
    if (d->service || d->coordinator || d->GameLocation(target) != ProtectedState::removed ||
        RemoveInstalledRegistryRow(d->directory, d->lease, *plan) != RegistryRemoval::already_absent ||
        !d->uninstall_journal.Advance(entry, UninstallJournal::Phase::queue_intent)) return UninstallFinish::failed;
    entry = d->uninstall_journal.Read();
    if (entry.phase != UninstallJournal::Phase::queue_intent) return UninstallFinish::failed;
  }
  if (d->service || d->coordinator) return UninstallFinish::failed;
  if (entry.phase == UninstallJournal::Phase::queue_intent) {
    const auto queued = QueueReinstallRegistry(d->directory, d->lease, *plan);
    if (queued != QueueReinstall::queued && queued != QueueReinstall::already_queued) return UninstallFinish::failed;
    if (!d->uninstall_journal.Advance(entry, UninstallJournal::Phase::download_queued)) return UninstallFinish::failed;
    entry = d->uninstall_journal.Read();
  }
  if (entry.phase != UninstallJournal::Phase::download_queued ||
      InspectReinstallRegistry(d->directory, d->lease, *plan) != ReinstallRegistry::queued ||
      !d->uninstall_journal.Clear(entry)) return UninstallFinish::failed;
  d->StartService();
  return impl_->ui.finish_download_maintenance(d->coordinator.get()) ? UninstallFinish::complete : UninstallFinish::failed;
}
#endif
}
