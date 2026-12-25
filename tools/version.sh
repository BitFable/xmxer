#!/bin/sh
# Prints the version from the latest v* git tag: "0.2.0" on the tag itself, "0.2.0.r3.gabc1234" three commits later.
# Without git or a tag (a downloaded source archive) it prints the fallback. XMXER_VERSION overrides everything.
if [ -n "${XMXER_VERSION:-}" ]; then
   echo "$XMXER_VERSION"
   exit
fi
v=$(git -C "$(dirname "$0")/.." describe --tags --long --match 'v[0-9]*' 2>/dev/null) || { echo 0.1.0; exit; }
echo "$v" | sed -E 's/^v//; s/-0-g[0-9a-f]+$//; s/-([0-9]+)-g/.r\1.g/; s/-/./g'
