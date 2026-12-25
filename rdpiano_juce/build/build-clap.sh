# Builds the CLAP version (rdpiano_juce/CMakeLists.txt) from the shared code
# of the Projucer build, which must be built first (build-win.sh,
# build-osx.sh or build-linux.sh). Extra arguments go to the CMake configure
# step. Output: rdpiano_juce/build-clap/rdpiano_juce_artefacts/Release/rdpiano_juce.clap
set -e
ROOT=$(cd "$(dirname "$0")/.."; pwd)
# clap-juce-extensions commit (it has no recent release tags)
COMMIT="${CLAP_JUCE_EXTENSIONS_COMMIT:-b37119e4ddf7da3cc386370ae51831c6b37c0333}"

cd "$ROOT"
if [ ! -d clap-juce-extensions ]; then
  git clone https://github.com/free-audio/clap-juce-extensions clap-juce-extensions
fi
git -C clap-juce-extensions checkout -q "$COMMIT" || {
  git -C clap-juce-extensions fetch -q origin
  git -C clap-juce-extensions checkout -q "$COMMIT"
}
git -C clap-juce-extensions submodule update --init --recursive

cmake -B build-clap -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build build-clap --config Release --target rdpiano_juce_CLAP --parallel
ls -d build-clap/rdpiano_juce_artefacts/Release/rdpiano_juce.clap
