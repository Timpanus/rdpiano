# Windows build. ARCH=x64 (default) or ARCH=ARM64; ARM64 must be built on an
# ARM64 machine (JUCE runs the plugin's manifest helpers after linking).
ROOT=$(cd "$(dirname "$0")/.."; pwd)
ARCH="${ARCH:-x64}"

# Resave jucer files
"$ROOT/build/bin/JUCE/Projucer.exe" --resave "$ROOT/rdpiano_juce.jucer"

VS_WHERE="C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"

# An MSBuild native to the machine: JUCE's LV2 post-build step refuses to
# cross-compile (the 32-bit MSBuild counts as an "x86" host)
if [ "$ARCH" = "ARM64" ]; then HOST_DIR=arm64; TOOLS=arm64; else HOST_DIR=amd64; TOOLS=x64; fi
MSBUILD_EXE=$("$VS_WHERE" -latest -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\\$HOST_DIR\MSBuild.exe" | head -n 1)
echo "$MSBUILD_EXE"

# The project asks for the VS2022 tools (v143). A machine with only a newer
# Visual Studio (GitHub's windows-11-arm image has only VS 2026) builds with
# the newest toolset it has instead.
VS_DIR=$("$VS_WHERE" -latest -property installationPath | tr -d '\r')
VS_DIR=$(cygpath -u "$VS_DIR" 2>/dev/null || echo "$VS_DIR")
TOOLSET_ARG=""
TOOLSETS=""
for d in "$VS_DIR"/MSBuild/Microsoft/VC/v*/Platforms/"$ARCH"/PlatformToolsets/v1*; do
  [ -d "$d" ] && TOOLSETS="$TOOLSETS$(basename "$d")
"
done
TOOLSETS=$(printf '%s' "$TOOLSETS" | sort -uV)
if [ -n "$TOOLSETS" ] && ! echo "$TOOLSETS" | grep -qx v143; then
  TOOLSET_ARG="//p:PlatformToolset=$(echo "$TOOLSETS" | tail -n 1)"
fi
echo "platform toolsets: $(echo $TOOLSETS); override: ${TOOLSET_ARG:-none}"

cd "$ROOT/Builds/VisualStudio2022"
"$MSBUILD_EXE" "rdpiano.sln" "//p:VisualStudioVersion=19.0" "//m" "//t:Build" "//p:Configuration=Release" "//p:Platform=$ARCH" "//p:PreferredToolArchitecture=$TOOLS" $TOOLSET_ARG
