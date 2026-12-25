# Prints the plugin version, set once in rdpiano_juce.jucer (Projucer:
# Project Settings > Project Version).
ROOT=$(cd "$(dirname "$0")/.."; pwd)
tr '\r\n' '  ' < "$ROOT/rdpiano_juce.jucer" | grep -o '<JUCERPROJECT[^>]*' | grep -o ' version="[^"]*"' | cut -d'"' -f2
