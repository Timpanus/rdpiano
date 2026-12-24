ROOT=$(cd "$(dirname "$0")/.."; pwd)
cd "$ROOT"
echo "$ROOT"

# Get the Projucer version
cd "$ROOT/JUCE"
JUCE_HASH=`git rev-parse HEAD`
JUCE_VERSION=`git tag --points-at HEAD`
echo "Juce Hash: $JUCE_HASH, Juce Version: $JUCE_VERSION"

# Download the Projucer
mkdir -p "$ROOT/build/bin"
cd "$ROOT/build/bin"

curl -v -L "https://github.com/juce-framework/JUCE/releases/download/$JUCE_VERSION/juce-$JUCE_VERSION-$OS.zip" --output "$ROOT/build/bin/JUCE.zip"
# unzip is not on every runner image (Windows no longer has it): fall back to
# 7-Zip, then Python's zipfile (which does not keep execute permissions, so
# unzip stays first for macOS / Linux)
if command -v unzip >/dev/null 2>&1; then
  unzip -q JUCE.zip
elif command -v 7z >/dev/null 2>&1; then
  7z x -y JUCE.zip >/dev/null
else
  python3 -m zipfile -e JUCE.zip . 2>/dev/null || python -m zipfile -e JUCE.zip .
fi
