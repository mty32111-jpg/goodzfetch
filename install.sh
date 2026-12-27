#!/bin/sh
set -eu
REPO="${GOODZFETCH_REPO:-mty32111-jpg/goodzfetch}"
[ "$(uname -s)" = Linux ] || { echo "Linux only" >&2; exit 1; }
command -v cc >/dev/null || { echo "Install a C compiler first (gcc or clang)" >&2; exit 1; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -fsSL "https://raw.githubusercontent.com/$REPO/main/src/goodzfetch.c" -o "$tmp/g.c"
mkdir -p "$HOME/.local/bin"
cc -O2 -std=c11 "$tmp/g.c" -o "$HOME/.local/bin/goodzfetch"
echo "Installed to ~/.local/bin/goodzfetch"
if curl -fsSL "https://raw.githubusercontent.com/$REPO/main/logos.db" -o "$tmp/logos.db" 2>/dev/null; then
    data="${XDG_DATA_HOME:-$HOME/.local/share}/goodzfetch"
    mkdir -p "$data"
    cp "$tmp/logos.db" "$data/logos.db"
    echo "Installed the logo pack"
fi
case ":$PATH:" in
    *":$HOME/.local/bin:"*) echo "Run it with: goodzfetch" ;;
    *)
        echo "~/.local/bin is not in your PATH. Add it once:"
        echo '  fish:      fish_add_path ~/.local/bin'
        echo '  bash/zsh:  add  export PATH="$HOME/.local/bin:$PATH"  to ~/.bashrc or ~/.zshrc'
        ;;
esac
