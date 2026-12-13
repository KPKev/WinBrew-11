#include "../src/shell.hpp"
#include "../src/privilege.hpp"
#include <filesystem>
#include <fstream>
#include <cassert>
#include <chrono>
#include <iostream>
namespace fs=std::filesystem;
void put(const fs::path&p,const std::string&s){std::ofstream(p,std::ios::binary)<<s;}
std::string get(const fs::path&p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
int main(){auto root=fs::absolute(fs::path("build")/("profile-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));auto old=root/"private",console=root/"console",profile=console/"WinBrew/Users/Default";fs::create_directories(old/"Desktop/.winbrew-trash/box");fs::create_directories(old/"Documents/nested");fs::create_directory(console);put(old/"Desktop/Note.txt","Owner text\r\n");put(old/"Documents/nested/report.txt","Report");put(old/"Desktop/.winbrew-trash/box/deleted.txt","Recoverable");put(old/"steam-secret","DO NOT MIGRATE");put(console/"game-files","DO NOT MODIFY");
auto s=std::make_unique<ww::Shell>();assert(s->init("assets",nullptr,nullptr,nullptr,(old/"settings.ini").string().c_str()));assert(s->configure_console_storage(console.string().c_str(),profile.string().c_str()));assert(s->file_user_root()==profile.string()&&s->file_c_root()==console.string());assert(get(profile/"Desktop/Note.txt")=="Owner text\r\n"&&get(profile/"Desktop/.winbrew-trash/box/deleted.txt")=="Recoverable");assert(fs::exists(old/"Desktop/Note.txt")&&!fs::exists(profile/"steam-secret")&&get(console/"game-files")=="DO NOT MODIFY");for(auto name:{"Desktop","Documents","Downloads","Pictures","Music","Videos"})assert(fs::is_directory(profile/name));char desktop[1024];s->desktop_folder(desktop,sizeof(desktop));assert(desktop==(profile/"Desktop").string());s->file_location_open(402);s->draw();assert(std::string(s->file_path)==console.string()&&s->file_drives.size()==1&&s->file_drives[0].letter=="C:");assert(s->file_friendly_path((profile/"Desktop").string().c_str())=="C:\\WinBrew\\Users\\Default\\Desktop");s->file_location_open(430);assert(std::string(s->file_path)==(profile/"Desktop").string());s->file_browser_action(2102);s->insert_text("C:\\WinBrew\\Users\\Default\\Documents");s->file_address_submit();assert(std::string(s->file_path)==(profile/"Documents").string());
// The original private profile remains after migration. Its old per-folder
// recovery items must also be visible in the current bin, without touching
// unrelated private data or other live files.
assert(s->prepare_recycle_bin());assert(!fs::exists(old/"Desktop/.winbrew-trash/box/deleted.txt"));
size_t recycled=0;for(const auto &entry:fs::recursive_directory_iterator(profile/"Desktop/.winbrew-trash"))if(entry.path().filename()=="deleted.txt"&&get(entry.path())=="Recoverable")++recycled;
assert(recycled==2&&get(old/"steam-secret")=="DO NOT MIGRATE"&&get(old/"Desktop/Note.txt")=="Owner text\r\n");
put(old/"Documents/.winbrew-trash","unexpected item");assert(!s->prepare_recycle_bin());
assert(get(old/"Documents/.winbrew-trash")=="unexpected item"&&get(old/"steam-secret")=="DO NOT MIGRATE");
fs::remove(old/"Documents/.winbrew-trash");
// Existing verified profile remains authoritative after edits/restart.
put(profile/"Desktop/Note.txt","New version");auto again=std::make_unique<ww::Shell>();assert(again->init("assets",nullptr,nullptr,nullptr,(old/"settings.ini").string().c_str()));assert(again->configure_console_storage(console.string().c_str(),profile.string().c_str()));assert(get(profile/"Desktop/Note.txt")=="New version");
again->window=0;again->new_document(1421);assert(again->window==4&&std::string(again->document.path).find((profile/"Desktop").string()+"/")==0);again->insert_text("Saved on large C");assert(again->document.save());assert(get(again->document.path)=="Saved on large C");again->document.close(true);again->window=1;again->file_location_open(420);again->draw();bool console_root=false;for(const auto&nav:again->file_nav)if(nav.label=="Console Root"&&nav.path=="/")console_root=true;assert(console_root);again->file_location_open(424);assert(std::string(again->file_path)=="/"&&again->file_current_label()=="Console Root");
// Unknown destinations, symlink sources and unfinished stages fail without replacement.
std::string why;auto conflict=console/"conflict";fs::create_directory(conflict);put(conflict/"keep.txt","Keep");assert(!ww::fileops::prepare_user_profile(old.string().c_str(),console.string().c_str(),conflict.string().c_str(),why)&&get(conflict/"keep.txt")=="Keep");auto staged=console/"stage";fs::create_directory(staged.string()+".migrating-v1");assert(!ww::fileops::prepare_user_profile(old.string().c_str(),console.string().c_str(),staged.string().c_str(),why));fs::create_symlink(console/"game-files",old/"Documents/link.txt");assert(!ww::fileops::prepare_user_profile(old.string().c_str(),console.string().c_str(),(console/"linked").string().c_str(),why)&&!fs::exists(console/"linked"));assert(get(console/"game-files")=="DO NOT MODIFY"&&get(old/"Desktop/Note.txt")=="Owner text\r\n");
auto original_bundle = root / "WinBrew";
auto moved_bundle = root / "moved-WinBrew";
const auto relative_profile = fs::path("userdata/app-state/Users/Default");
fs::create_directory(original_bundle);
auto portable = std::make_unique<ww::Shell>();
assert(portable->init("assets", nullptr, nullptr, nullptr, (old/"settings.ini").string().c_str()));
assert(portable->configure_portable_storage(original_bundle.string().c_str(), profile.string().c_str()));
assert(ww::privilege::uses_app_user((original_bundle/relative_profile/"Desktop").string()));
assert(!ww::privilege::uses_app_user((original_bundle/"userdata/app-state/../Users/Default").string()));
const auto former_bundle = root/"former-WinBrew";
const auto former_profile = former_bundle/"userdata/Users/Default";
fs::create_directories(former_profile/"Documents");
put(former_profile/".winbrew-profile-v2","WINBREW_USER_PROFILE_V2\nuserdata/Users/Default\n");
put(former_profile/"Documents/older.blend","Keep earlier portable edits");
assert(ww::fileops::prepare_portable_user_profile(old.c_str(), profile.c_str(), former_bundle.c_str(), why));
assert(get(former_bundle/relative_profile/"Documents/older.blend") == "Keep earlier portable edits");
assert(get(former_profile/"Documents/older.blend") == "Keep earlier portable edits");
assert(ww::fileops::prepare_portable_user_profile(old.c_str(), profile.c_str(), original_bundle.c_str(), why));
fs::create_directories(old/"Desktop/.winbrew-trash/legacy-only");
put(old/"Desktop/.winbrew-trash/legacy-only/keep.txt", "Original remains until cleanup");
assert(portable->prepare_recycle_bin());
assert(get(old/"Desktop/.winbrew-trash/legacy-only/keep.txt") == "Original remains until cleanup");
assert(get(original_bundle/relative_profile/"Desktop/Note.txt") == "New version");
put(original_bundle/relative_profile/"Desktop/Note.txt", "Edited in portable install");
const auto new_document = original_bundle/relative_profile/"Documents/new.txt";
const auto recycle = original_bundle/relative_profile/"Desktop/.winbrew-trash";
put(new_document, "Recover after a move");
ww::fileops::Info item{};
char recovered[1024]{};
assert(ww::fileops::inspect(new_document.c_str(), item) == 0);
assert(ww::fileops::trash(new_document.c_str(), item, recovered, sizeof(recovered), recycle.c_str()));
const auto box = fs::path(recovered).parent_path().filename();
fs::rename(original_bundle, moved_bundle);
assert(ww::fileops::prepare_portable_user_profile((root/"unavailable").string().c_str(),
    (root/"unavailable-fixed").string().c_str(), moved_bundle.string().c_str(), why));
const auto moved_box = moved_bundle/relative_profile/"Desktop/.winbrew-trash"/box;
std::string origin;
assert(ww::fileops::recovery_original_path(moved_box.c_str(), "new.txt", origin));
assert(fs::path(origin) == moved_bundle/relative_profile/"Documents/new.txt");
assert(get(moved_box/"new.txt") == "Recover after a move");
ww::fileops::Clipboard recycle_item;
assert(recycle_item.copy((moved_box/"new.txt").c_str()));
ww::fileops::CrossVolumeRecycle restore;
assert(restore.begin_restore(recycle_item, fs::path(origin).parent_path().c_str(),
    moved_box.parent_path().c_str(), (moved_bundle/relative_profile).c_str()));
for (int step = 0; restore.busy() && step < 10000; ++step) restore.step();
assert(restore.state == ww::fileops::State::complete);
assert(get(origin) == "Recover after a move" && !fs::exists(moved_box/"new.txt"));
assert(get(moved_bundle/relative_profile/"Desktop/Note.txt") == "Edited in portable install");
assert(fs::exists(old/"Desktop/Note.txt"));
assert(!ww::fileops::prepare_user_profile(old.string().c_str(), moved_bundle.string().c_str(),
    (moved_bundle/relative_profile).string().c_str(), why));
assert(moved_bundle.parent_path() == root);
fs::remove_all(moved_bundle);
assert(!fs::exists(moved_bundle));
assert(fs::exists(profile/"Desktop/Note.txt") && get(console/"game-files") == "DO NOT MODIFY");
assert(root.parent_path()==fs::absolute("build"));fs::remove_all(root);std::cout<<"PASS: verified personal profile/recovery copy, originals retained, internal/game exclusion, C aliases/known folders, restart edits, conflict/stage/link refusal\n";}
