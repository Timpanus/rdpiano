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

cd "$ROOT/Builds/VisualStudio2022"
"$MSBUILD_EXE" "rdpiano.sln" "//p:VisualStudioVersion=19.0" "//m" "//t:Build" "//p:Configuration=Release" "//p:Platform=$ARCH" "//p:PreferredToolArchitecture=$TOOLS"
