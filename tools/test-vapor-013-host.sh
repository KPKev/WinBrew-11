#!/usr/bin/env bash
# Build the portable updater and exercise the Steam services from the pinned release on Linux.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=$(realpath "${1:-build/upstream-playden-0.13/repository.git}")
if [[ -n "${VAPOR_HOST_TEST_OUTPUT:-}" ]]; then
  out=$(realpath -m "$VAPOR_HOST_TEST_OUTPUT")
  mkdir "$out"
else
  out=$(mktemp -d)
  trap 'rm -rf -- "$out"' EXIT
fi
tree="$out/playden"
bash tools/prepare-vapor-013-userspace.sh "$repo" "$tree"
src="$tree/src"
mkdir "$out/obj"
flags=(-std=c++20 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$src" -I"$out" -I"$tree/tests" -I"$tree/third_party/miniz" -I"$tree/third_party/utf8proc"
       -DPLAYDEN_VERSION='"0.13.0"' -DMINIZ_NO_TIME -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -DMINIZ_NO_ARCHIVE_WRITING_APIS)
cc -w -DMINIZ_NO_TIME -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -DMINIZ_NO_ARCHIVE_WRITING_APIS -c "$tree/third_party/miniz/miniz.c" -o "$out/obj/miniz.o"
cc -DUTF8PROC_STATIC -c "$tree/third_party/utf8proc/utf8proc.c" -o "$out/obj/utf8proc.o"
sources=(update/{version,file_ops,zip_extract,release,asset_download,app_swap,update_service}
         steam/backend/{json,auth_messages,cm_messages,proto_wire,token_claims}
         steam/{session_store,service,app_details_service,download_server_service,friends_service,store_details_service,install_volumes,cloud_service}
         installs/{install_service,install_record} library/{cache,game_ref,query,store,service} stores/registry
         platform/{storage,durable_storage,effective_uid,random_id})
libs=()
prefix=${VAPOR_STEAM_PREFIX:-}
if [[ -n "$prefix" ]]; then
  flags+=(-I"$prefix/include" -I"$tree/third_party/stb" -I"$tree/third_party/lzma-sdk"
          -I"$tree/third_party/zstd" -I"$tree/third_party/zstd/common")
  sources+=(runtime/{kit_admission,kit_trust,kit_manifest,artifact_hash,game_probe,prospero_profile,steamworks,steam_stub,workshop_acf}
            platform/{managed_directory,managed_file_lock} steam/local_session_repository
            steam/backend/{http_client,native_network,ws_client,auth_client,password_crypto,library_client,cm_client,binary_kv}
            steam/backend/{app_info,app_info_http,app_names,entitled_library,family_groups,content_language,cm_app_details,gzip,vdf}
            steam/backend/{cdn_client,cloud_messages,cloud_mapping,cloud_sync,steam_cloud_runner}
            steam/backend/{depot_installer,depot_chunk,depot_manifest,game_path,shared_redist,steam_install_runner}
            steam/backend/{workshop_client,workshop_legacy,workshop_items})
  cc -c "$tree/third_party/qrcodegen/qrcodegen.c" -o "$out/obj/qrcodegen.o"
  cc -c "$tree/third_party/lzma-sdk/LzmaDec.c" -o "$out/obj/lzma.o"
  for unit in "$tree"/third_party/zstd/{common,decompress}/*.c; do
    cc -DZSTD_DISABLE_ASM=1 -DZSTD_LEGACY_SUPPORT=0 -DZSTD_TRACE=0 \
      -I"$tree/third_party/zstd" -I"$tree/third_party/zstd/common" -c "$unit" -o "$out/obj/$(basename "${unit%.c}").o"
  done
  libs+=("$prefix"/lib/{libcurl,libmbedtls,libmbedx509,libmbedcrypto,libeverest,libp256m}.a)
fi
compile_unit() {
  local unit=$1
  g++ "${flags[@]}" -c "$src/$unit.cpp" -o "$out/obj/${unit//\//_}.o"
}
for ((i=0; i<${#sources[@]}; i+=6)); do
  jobs=()
  for unit in "${sources[@]:i:6}"; do compile_unit "$unit" & jobs+=($!); done
  for job in "${jobs[@]}"; do wait "$job"; done
done
ar rcs "$out/services.a" "$out"/obj/*.o
run_test() {
  local name=$1
  shift
  g++ "${flags[@]}" "$tree/tests/${name}_test.cpp" "$out/services.a" "${libs[@]}" -o "$out/$name"
  "$out/$name" "$@"
  echo "PASS $name"
}
for suite in version release zip download swap service; do run_test "self_update_$suite"; done
for suite in proto_wire steam_json token_claims session_store steam_auth friends_service store_details install_service cloud_service; do run_test "$suite"; done
run_test auth_messages "$tree/fixtures/steam/auth"
if [[ -n "$prefix" ]]; then
  run_test auth_client
  run_test library_client "$tree/fixtures/steam/library"
  g++ "${flags[@]}" tests/vapor_owned_library_test.cpp "$out/services.a" "${libs[@]}" -o "$out/vapor-owned-library"
  "$out/vapor-owned-library"
  run_test cm_messages "$tree/fixtures/steam/cm"
fi
for adapter in controller artwork ui_adapter downloads runtime; do
  g++ "${flags[@]}" -Isrc -I"$tree/third_party/qrcodegen" -c "src/steam_integration/$adapter.cpp" -o "$out/$adapter.o"
done
g++ "${flags[@]}" tests/steam_library_refresh_test.cpp "$out/controller.o" "$out/services.a" -o "$out/vapor-library-refresh"
"$out/vapor-library-refresh"
app_objects=()
update_flags=()
if [[ -n "$prefix" ]]; then
  app_objects=("$out"/{runtime,controller,artwork,ui_adapter,downloads}.o)
  update_flags=(-DWW_TEST_VAPOR_SHELL)
  app_sources=(steam_integration/{launch_details,remember_setting,ready_launch,preparation,cloud_runtime,cloud_preflight,controller_layouts}
               shell vapor_shortcuts desktop_ui preferences pointer controller_input explorer privilege explorer_fileops explorer_context
               notepad_document notepad_ui paint image_codec game_inventory web_history tray_ui icons text_input keyboard_ui hid_input)
  mkdir "$out/app"
  for unit in "${app_sources[@]}"; do
    object="$out/app/${unit//\//_}.o"
    g++ "${flags[@]}" -Isrc -I"$tree/third_party/qrcodegen" -c "src/$unit.cpp" -o "$object"
    app_objects+=("$object")
  done
fi
g++ "${flags[@]}" "${update_flags[@]}" -Isrc src/steam_integration/backend_updates.cpp tests/vapor_backend_updates_test.cpp \
  "${app_objects[@]}" "$out/services.a" "${libs[@]}" -o "$out/vapor-update"
"$out/vapor-update"

if [[ "${VAPOR_HOST_LIVE:-0}" == 1 ]]; then
  [[ -n "$prefix" ]] || { echo "Live checks require VAPOR_STEAM_PREFIX" >&2; exit 2; }
  g++ "${flags[@]}" -Isrc tests/vapor_013_live_test.cpp src/steam_integration/backend_updates.cpp \
    "${app_objects[@]}" "$out/services.a" "${libs[@]}" -o "$out/vapor-live"
  "$out/vapor-live" "$out/WinBrew" "$prefix/cacert.pem"
fi
