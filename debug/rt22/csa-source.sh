# Select the original, unwrapped library from the configured build tree.
if [ -z "${CSA_SRC:-}" ] && [ -f "$out/pkg/libdvbcsa.source" ]; then
    read -r CSA_SRC < "$out/pkg/libdvbcsa.source"
fi
if [ -z "${CSA_SRC:-}" ]; then
    set -- "$out"/pkg/libdvbcsa.*/libdvbcsa/src/.libs/libdvbcsa.a
    [ "$#" = 1 ] || { echo "Set CSA_SRC to a configured libdvbcsa tree" >&2; exit 1; }
    src=${1%/src/.libs/*}
else
    src=$CSA_SRC
fi
test -s "$src/config.h"
test -s "$src/src/.libs/libdvbcsa.a"
