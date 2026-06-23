#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_DIR="$ROOT_DIR"
BUILD_DIR="$SRC_DIR/build-macos"
PREFIX="$SRC_DIR/_install"
DIST_DIR="$ROOT_DIR/dist"
APP_NAME="Papers"
APP_BUNDLE="$DIST_DIR/$APP_NAME.app"
BUNDLE_ID="org.gnome.Papers"
EXECUTABLE="papers"
BREW_PREFIX="${HOMEBREW_PREFIX:-/opt/homebrew}"
LOG_FILE="$DIST_DIR/papers-launch.log"
ADWAITA_ICON_DIR="$BREW_PREFIX/share/icons/Adwaita"
LIBARCHIVE_PKGCONFIG="$BREW_PREFIX/opt/libarchive/lib/pkgconfig"

verify=false
launch=true

for arg in "$@"; do
  case "$arg" in
    --verify)
      verify=true
      ;;
    --no-launch)
      launch=false
      ;;
    *)
      echo "Unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

export PATH="$HOME/.cargo/bin:$BREW_PREFIX/bin:/usr/bin:/bin:/usr/sbin:/sbin:$PATH"
if [[ -d "$LIBARCHIVE_PKGCONFIG" ]]; then
  export PKG_CONFIG_PATH="$LIBARCHIVE_PKGCONFIG${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
export CARGO_REGISTRY_MIRROR="${CARGO_REGISTRY_MIRROR:-sparse+https://mirrors.ustc.edu.cn/crates.io-index/}"
export CARGO_NET_RETRY="${CARGO_NET_RETRY:-10}"
export CARGO_HTTP_MULTIPLEXING="${CARGO_HTTP_MULTIPLEXING:-false}"

MESON_OPTIONS=(
  --prefix "$PREFIX"
  -Dnautilus=false
  -Dthumbnailer=false
  -Dpreviewer=false
  -Ddocumentation=false
  -Duser_doc=false
  -Dintrospection=disabled
  -Dtests=false
  -Dfile_tests=false
  -Dkeyring=disabled
)

if [[ ! -f "$SRC_DIR/meson.build" ]]; then
  echo "Missing Papers source tree: $SRC_DIR" >&2
  exit 1
fi

if ! command -v cargo >/dev/null 2>&1; then
  echo "Missing Rust toolchain. Install it with rustup, then rerun this script." >&2
  exit 1
fi

if [[ "$launch" == true ]]; then
  pkill -x "$EXECUTABLE" 2>/dev/null || true
fi

configure_cargo_registry() {
  local cargo_home="$BUILD_DIR/cargo-home"

  [[ -n "$CARGO_REGISTRY_MIRROR" ]] || return 0

  mkdir -p "$cargo_home"
  cat > "$cargo_home/config.toml" <<CARGO
[source.crates-io]
replace-with = "mirror"

[source.mirror]
registry = "$CARGO_REGISTRY_MIRROR"

[net]
retry = $CARGO_NET_RETRY

[http]
multiplexing = $CARGO_HTTP_MULTIPLEXING
CARGO
}

pushd "$SRC_DIR" >/dev/null
if [[ ! -f "$BUILD_DIR/meson-private/build.dat" ]]; then
  meson setup "$BUILD_DIR" "$SRC_DIR" "${MESON_OPTIONS[@]}"
else
  meson setup --reconfigure "${MESON_OPTIONS[@]}" "$BUILD_DIR"
fi

configure_cargo_registry
meson compile -C "$BUILD_DIR"
meson install -C "$BUILD_DIR"
popd >/dev/null

if [[ -d "$APP_BUNDLE" ]]; then
  chmod -R u+w "$APP_BUNDLE" 2>/dev/null || true
  rm -rf "$APP_BUNDLE"
fi

mkdir -p "$APP_BUNDLE/Contents/MacOS" "$APP_BUNDLE/Contents/Resources"
cp "$SRC_DIR/build-aux/macos/Papers.icns" \
  "$APP_BUNDLE/Contents/Resources/Papers.icns"
mkdir -p "$APP_BUNDLE/Contents/Resources/_install"
cp -R "$PREFIX/." "$APP_BUNDLE/Contents/Resources/_install/"
if [[ -d "$ADWAITA_ICON_DIR" ]]; then
  mkdir -p "$APP_BUNDLE/Contents/Resources/_install/share/icons/Adwaita"
  cp -RL "$ADWAITA_ICON_DIR/." \
    "$APP_BUNDLE/Contents/Resources/_install/share/icons/Adwaita/"
else
  echo "Warning: missing Adwaita icon theme. Install it with: brew install adwaita-icon-theme" >&2
fi

cat > "$APP_BUNDLE/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple Computer//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key>
  <string>English</string>
  <key>CFBundleExecutable</key>
  <string>$EXECUTABLE</string>
  <key>CFBundleIdentifier</key>
  <string>$BUNDLE_ID</string>
  <key>CFBundleName</key>
  <string>$APP_NAME</string>
  <key>CFBundleDisplayName</key>
  <string>$APP_NAME</string>
  <key>CFBundleIconFile</key>
  <string>Papers.icns</string>
  <key>CFBundleShortVersionString</key>
  <string>50.0</string>
  <key>CFBundleInfoDictionaryVersion</key>
  <string>6.0</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>LSApplicationCategoryType</key>
  <string>public.app-category.productivity</string>
  <key>LSMinimumSystemVersion</key>
  <string>14.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
  <key>CFBundleDocumentTypes</key>
  <array>
    <dict>
      <key>CFBundleTypeRole</key>
      <string>Viewer</string>
      <key>CFBundleTypeExtensions</key>
      <array>
        <string>pdf</string>
        <string>cbz</string>
        <string>cbr</string>
        <string>cb7</string>
        <string>djvu</string>
        <string>tiff</string>
        <string>tif</string>
      </array>
      <key>LSItemContentTypes</key>
      <array>
        <string>com.adobe.pdf</string>
        <string>public.comic-archive-zip</string>
        <string>public.comic-archive-rar</string>
        <string>public.comic-archive-7z</string>
        <string>public.tiff</string>
      </array>
    </dict>
  </array>
  <key>UTImportedTypeDeclarations</key>
  <array>
    <dict>
      <key>UTTypeIdentifier</key>
      <string>public.comic-archive-zip</string>
      <key>UTTypeConformsTo</key>
      <array>
        <string>public.archive</string>
        <string>public.data</string>
      </array>
      <key>UTTypeDescription</key>
      <string>Comic Archive Zip</string>
      <key>UTTypeTagSpecification</key>
      <dict>
        <key>public.filename-extension</key>
        <array>
          <string>cbz</string>
        </array>
        <key>public.mime-type</key>
        <string>application/x-cbz</string>
      </dict>
    </dict>
    <dict>
      <key>UTTypeIdentifier</key>
      <string>public.comic-archive-rar</string>
      <key>UTTypeConformsTo</key>
      <array>
        <string>public.archive</string>
        <string>public.data</string>
      </array>
      <key>UTTypeDescription</key>
      <string>Comic Archive Rar</string>
      <key>UTTypeTagSpecification</key>
      <dict>
        <key>public.filename-extension</key>
        <array>
          <string>cbr</string>
        </array>
        <key>public.mime-type</key>
        <string>application/x-cbr</string>
      </dict>
    </dict>
    <dict>
      <key>UTTypeIdentifier</key>
      <string>public.comic-archive-7z</string>
      <key>UTTypeConformsTo</key>
      <array>
        <string>public.archive</string>
        <string>public.data</string>
      </array>
      <key>UTTypeDescription</key>
      <string>Comic Archive 7zip</string>
      <key>UTTypeTagSpecification</key>
      <dict>
        <key>public.filename-extension</key>
        <array>
          <string>cb7</string>
        </array>
        <key>public.mime-type</key>
        <string>application/x-cb7</string>
      </dict>
    </dict>
  </array>
</dict>
</plist>
PLIST

cc "$ROOT_DIR/script/macos_launcher.c" -o "$APP_BUNDLE/Contents/MacOS/$EXECUTABLE"
chmod +x "$APP_BUNDLE/Contents/MacOS/$EXECUTABLE"
/usr/bin/touch "$APP_BUNDLE"

if [[ "$launch" == true ]]; then
  sleep 1
  /usr/bin/open -n "$APP_BUNDLE"

  if [[ "$verify" == true ]]; then
    found=false
    for _ in {1..40}; do
      if pgrep -x "$EXECUTABLE" >/dev/null 2>&1 ||
         pgrep -f "$PREFIX/bin/$EXECUTABLE" >/dev/null 2>&1; then
        found=true
        break
      fi
      sleep 0.25
    done

    if [[ "$found" != true ]]; then
      echo "$APP_NAME did not appear as a running process." >&2
      [[ -f "$LOG_FILE" ]] && tail -n 80 "$LOG_FILE" >&2
      exit 1
    fi

    for _ in {1..12}; do
      sleep 0.25
      if ! pgrep -x "$EXECUTABLE" >/dev/null 2>&1 &&
         ! pgrep -f "$PREFIX/bin/$EXECUTABLE" >/dev/null 2>&1; then
        echo "$APP_NAME launched, then exited during verification." >&2
        [[ -f "$LOG_FILE" ]] && tail -n 80 "$LOG_FILE" >&2
        exit 1
      fi
    done

    echo "$APP_NAME is running from $APP_BUNDLE"
    exit 0
  fi
fi

echo "Built app bundle: $APP_BUNDLE"
