# Local Windows build that adds the VST2 format.
#
# The Steinberg VST2 SDK is not redistributable and not available on CI, so
# rdpiano_juce.jucer itself stays VST2-free. This script derives a copy of the
# project in rdpiano_juce/vst2_local (gitignored) with VST2 enabled and builds
# it. Requires the same setup as build-win.sh (JUCE + Projucer downloaded).
#
#   VST2_SDK=/path/to/VST2_SDK sh rdpiano_juce/build/build-win-vst2.sh
#
# VST2_SDK must be the folder that contains pluginterfaces/vst2.x/aeffect.h.
# Output: rdpiano_juce/vst2_local/Builds/VisualStudio2022/x64/Release/VST/

set -e
ROOT=$(cd "$(dirname "$0")/.."; pwd)

if [ -z "$VST2_SDK" ] || [ ! -f "$VST2_SDK/pluginterfaces/vst2.x/aeffect.h" ]; then
  echo "Set VST2_SDK to the folder containing pluginterfaces/vst2.x/aeffect.h" >&2
  exit 1
fi
SDK_WIN=$(cygpath -w "$VST2_SDK" 2>/dev/null || echo "$VST2_SDK")

OUT="$ROOT/vst2_local"
mkdir -p "$OUT"

# Paths in the derived project are one level deeper; add buildVST and point
# the VS2022 exporter at the SDK.
sed -E \
  -e 's/ (file|headerPath)="([^"]+)"/ \1="..\/\2"/g' \
  -e 's#path="\./JUCE/modules"#path="../JUCE/modules"#g' \
  -e 's/pluginFormats="([^"]*)"/pluginFormats="\1,buildVST"/' \
  -e "s#<VS2022 targetFolder=\"Builds/VisualStudio2022\">#<VS2022 targetFolder=\"Builds/VisualStudio2022\" vstLegacyFolder=\"$(echo "$SDK_WIN" | sed 's/\\/\\\\/g')\">#" \
  "$ROOT/rdpiano_juce.jucer" > "$OUT/rdpiano_juce.jucer"

"$ROOT/build/bin/JUCE/Projucer.exe" --resave "$OUT/rdpiano_juce.jucer"

VS_WHERE="C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
# the 64-bit MSBuild: JUCE's LV2 post-build step refuses "x86" hosts
MSBUILD_EXE=$("$VS_WHERE" -latest -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\amd64\MSBuild.exe" | head -n 1)

cd "$OUT/Builds/VisualStudio2022"
"$MSBUILD_EXE" "rdpiano.sln" "//p:VisualStudioVersion=19.0" "//m" "//t:Build" "//p:Configuration=Release" "//p:PlatformTarget=x64" "//p:PreferredToolArchitecture=x64"
