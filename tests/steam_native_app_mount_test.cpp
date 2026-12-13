// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/steam_integration/native_app_mount.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <string>
#include <unistd.h>
int main() {
  char path[] = "/tmp/wine11-app-mount-XXXXXX"; assert(mkdtemp(path));
  std::filesystem::path root(path), alias = root / "alias";
  assert(symlink(path, alias.c_str()) == 0);
  int anchor = open(path, O_RDONLY | O_DIRECTORY); assert(anchor >= 0);
  const char* bad[] = {"/tmp", alias.c_str()};
  char out[1024];
  assert(!ww::steam_integration::ResolvePackagedCa(anchor, bad, 2, out, sizeof(out)) && !out[0]);
  const char* good[] = {"/tmp", path};
  assert(ww::steam_integration::ResolvePackagedCa(anchor, good, 2, out, sizeof(out)));
  assert(std::string(out) == std::string(path) + "/assets/steam/cacert.pem");
  assert(!ww::steam_integration::ResolvePackagedCa(anchor, good, 2, out, 4) && !out[0]);
  const auto nested = root / "homebrew/PPSA77382";
  std::filesystem::create_directories(nested);
  int physical = open(nested.c_str(), O_RDONLY | O_DIRECTORY); assert(physical >= 0);
  std::filesystem::create_directory_symlink(root / "homebrew", root / "linked-homebrew");
  const auto linked = root / "linked-homebrew/PPSA77382";
  const char* link_only[] = {linked.c_str()};
  assert(!ww::steam_integration::ResolvePortableAppRoot(physical, link_only, 1, out, sizeof(out)) && !out[0]);
  const char* portable[] = {linked.c_str(), nested.c_str()};
  assert(ww::steam_integration::ResolvePortableAppRoot(physical, portable, 2, out, sizeof(out)));
  assert(std::filesystem::path(out) == nested);
  const auto new_root = root / "moved/PPSA77382";
  std::filesystem::create_directory(new_root.parent_path());
  std::filesystem::rename(nested, new_root);
  const char* moved[] = {nested.c_str(), new_root.c_str()};
  assert(ww::steam_integration::ResolvePortableAppRoot(physical, moved, 2, out, sizeof(out)));
  assert(std::filesystem::path(out) == new_root);
  const char* ambiguous[] = {new_root.c_str(), new_root.c_str()};
  assert(!ww::steam_integration::ResolvePortableAppRoot(physical, ambiguous, 2, out, sizeof(out)) && !out[0]);
  assert(ww::steam_integration::PreparePortableAppState(physical, new_root.c_str(), geteuid(), out, sizeof(out)));
  assert(std::filesystem::path(out) == new_root / "userdata/app-state");
  assert(ww::steam_integration::PreparePortableAppState(physical, new_root.c_str(), geteuid(), out, sizeof(out)));
  assert(!ww::steam_integration::PreparePortableAppState(anchor, new_root.c_str(), geteuid(), out, sizeof(out)));
  std::filesystem::remove(new_root / "userdata/app-state");
  std::filesystem::create_directory_symlink(root, new_root / "userdata/app-state");
  assert(!ww::steam_integration::PreparePortableAppState(physical, new_root.c_str(), geteuid(), out, sizeof(out)));
  assert(std::filesystem::read_symlink(new_root / "userdata/app-state") == root);
  close(physical);
  close(anchor); std::filesystem::remove_all(root);
  std::puts("PASS: packaged Steam CA path binds to the anchored app mount");
}
