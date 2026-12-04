#!/usr/bin/env bash
set -euo pipefail

source_dir="$1"
build_dir="$2"
compiler="$3"
architecture="$4"
archive_tool="$5"
ranlib_tool="$6"

deployment_target="${MACOSX_DEPLOYMENT_TARGET:-}"
if [[ ! "$deployment_target" =~ ^[1-9][0-9]*(\.[0-9]+){0,2}$ ]]; then
  echo "MACOSX_DEPLOYMENT_TARGET must contain a macOS version such as 14.4." >&2
  exit 1
fi

source_dir="$(cd "$source_dir" && pwd -P)"
mkdir -p "$build_dir"
build_dir="$(cd "$build_dir" && pwd -P)"
# 清理只允许落在独立生成目录，不能把源码目录作为 make clean 的工作目录。
case "$build_dir/" in
  "$source_dir/"*) echo "FFmpeg build directory must be outside its source directory." >&2; exit 1 ;;
esac
case "$source_dir/" in
  "$build_dir/"*) echo "FFmpeg build directory must not contain its source directory." >&2; exit 1 ;;
esac
cd "$build_dir"

vendor_prefix="$build_dir/vendor-install"
vendor_build="$build_dir/vendor-build"
deployment_stamp="$build_dir/macos-deployment-target.stamp"
previous_target=""
if [[ -f "$deployment_stamp" ]]; then
  IFS= read -r previous_target < "$deployment_stamp" || true
fi
# 即使同一目标的增量构建失败，也不能留下本次已成功安装的假标记。
rm -f "$deployment_stamp"
if [[ "$previous_target" != "$deployment_target" ]]; then
  clean_log="$build_dir/deployment-clean.log"
  printf 'MACOSX_DEPLOYMENT_TARGET: %s -> %s\n' \
    "${previous_target:-unrecorded}" "$deployment_target" > "$clean_log"
  # 旧静态对象可在最终 minOS 较低的主程序中继续存活，必须重新编译而非改 load command。
  # x264/lame 还要重新 configure，避免沿用高版本系统下的旧功能探测结果。
  for generated_dir in "$vendor_build" "$vendor_build/x264" "$vendor_build/lame" "$vendor_build/dav1d"; do
    if [[ -L "$generated_dir" ]]; then
      echo "Refusing to clean a symlinked codec build directory: $generated_dir" >&2
      exit 1
    fi
  done
  clean_generated() {
    printf '\nRunning:' >> "$clean_log"
    printf ' %q' "$@" >> "$clean_log"
    printf '\n' >> "$clean_log"
    "$@" >> "$clean_log" 2>&1 || { tail -n 80 "$clean_log" >&2; exit 1; }
  }
  if [[ -f ffbuild/config.mak ]]; then
    clean_generated make clean
    # 上游 clean 只覆盖固定目录层级，h26x 等更深层的汇编对象仍可能残留。
    # 不跟随链接，且跳过另行清理的 codec 构建树，只移除本生成目录的对象文件。
    clean_generated find "$build_dir" -path "$vendor_build" -prune -o \
      -type f -name '*.o' -exec rm -f '{}' +
  fi
  if [[ -f "$vendor_build/x264/config.mak" ]]; then
    clean_generated make -C "$vendor_build/x264" distclean
  fi
  if [[ -f "$vendor_build/lame/Makefile" ]]; then
    clean_generated make -C "$vendor_build/lame" distclean
  fi
  if [[ -f "$vendor_build/dav1d/build.ninja" ]]; then
    clean_generated ninja -C "$vendor_build/dav1d" -t clean
  fi
fi
bash "$source_dir/../build-media-codecs.sh" "$source_dir/.." \
  "$vendor_build" "$vendor_prefix" Darwin "$compiler" "$architecture" \
  "" "$archive_tool" "$ranlib_tool"

export PKG_CONFIG_LIBDIR="$vendor_prefix/lib/pkgconfig"
export PKG_CONFIG_PATH=

if ! "$source_dir/configure" \
  "--prefix=$build_dir/install" \
  --disable-programs --disable-doc --disable-debug \
  --disable-autodetect --enable-zlib \
  --enable-audiotoolbox --enable-videotoolbox \
  --enable-gpl --disable-nonfree \
  --enable-libdav1d --enable-libx264 --enable-libmp3lame \
  --pkg-config-flags=--static \
  "--extra-cflags=-I$vendor_prefix/include" \
  "--extra-ldflags=-L$vendor_prefix/lib" \
  --enable-pic --enable-static --disable-shared \
  --target-os=darwin "--arch=$architecture" \
  "--cc=$compiler" "--ar=$archive_tool" "--ranlib=$ranlib_tool" \
  > configure.log 2>&1; then
  tail -n 80 configure.log >&2
  exit 1
fi

rm -f libmaifftools.a fftools/ffmpeg.o fftools/ffprobe.o \
  fftools/cmdutils.o fftools/opt_common.o
make -j6 > build.log 2>&1 || { tail -n 80 build.log >&2; exit 1; }
make -j6 libmaifftools.a >> build.log 2>&1 || { tail -n 80 build.log >&2; exit 1; }
make install > install.log 2>&1 || { tail -n 80 install.log >&2; exit 1; }
# 所有静态库和头文件均已安装后，才将本目标记录为可复用的成功缓存。
printf '%s\n' "$deployment_target" > "$deployment_stamp.tmp"
mv -f "$deployment_stamp.tmp" "$deployment_stamp"
