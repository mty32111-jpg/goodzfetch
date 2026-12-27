# Goodzfetch

A fast, riceable system fetch for Linux, written in C with a thin Python wrapper.

![Goodzfetch in the grouped layout](docs/preview.png)

## Install

You need a C compiler and curl. On Arch: `sudo pacman -S --needed base-devel curl`

    curl -fsSL https://raw.githubusercontent.com/mty32111-jpg/goodzfetch/main/install.sh | sh

Then run `goodzfetch`. Run the same install line again to update.

Other ways:

    pipx install git+https://github.com/mty32111-jpg/goodzfetch    # needs Python
    make install                                                   # from a clone

## Commands

These are saved, so you only type them once.

| Command | What it does |
| --- | --- |
| `goodzfetch layout groups` | rows sorted into coloured sections |
| `goodzfetch layout box` | one framed list (default) |
| `goodzfetch layout plain` | no frame |
| `goodzfetch themes` | preview the themes |
| `goodzfetch theme aurora` | use a theme (`random` picks one each run, `none` undoes it) |
| `goodzfetch animate on` | animated reveal and colour sweep |
| `goodzfetch icons emoji` | `auto`, `off`, `emoji` or `nerd` |
| `goodzfetch logo random` | `auto`, `random`, a design name or a text file |
| `goodzfetch hide disk` | remove a row |
| `goodzfetch show swap` | add a row |
| `goodzfetch modules` | list the rows you can add |
| `goodzfetch set box double` | change any setting below |
| `goodzfetch edit` | open the config in `$EDITOR` (nano if unset) |
| `goodzfetch config` | show where the config is and what's in it |
| `goodzfetch reset` | back to defaults, old config kept as `config.conf.bak` |
| `goodzfetch help` | short help |

### Try without saving

    goodzfetch -t vapor            # theme
    goodzfetch -l groups           # layout
    goodzfetch -a                  # animate
    goodzfetch -s gap=6            # any setting
    goodzfetch -c my.conf          # another config file
    goodzfetch --json              # machine-readable
    goodzfetch --no-color

## Settings

Use with `goodzfetch set KEY VALUE`, or edit `~/.config/goodzfetch/config.conf`.
Quote values that contain `#` or spaces: `goodzfetch set gradient '#ff0080,#00ffcc'`

| Key | Values |
| --- | --- |
| `gradient` | `auto`, `none`, `sunset`, `ocean`, `aurora`, `vapor`, `fire`, `mocha`, `rainbow`, `matrix`, `mono`, or hex colours |
| `direction` | `vertical`, `horizontal`, `diagonal` |
| `group_colors` | comma-separated colours, or `gradient` |
| `logo_color` | a colour; turns the gradient off |
| `accent_color` | second colour in the built-in art when the gradient is off |
| `key_color`, `title_color`, `value_color` | a colour, `auto` or `gradient` |
| `separator` | text between label and value |
| `box` | `none`, `rounded`, `square`, `double`, `heavy` |
| `box_title` | `on`, `off` |
| `box_footer` | `greeting`, `none`, or any text |
| `bar` | `on`, `off` |
| `bar_width` | 1 to 40 |
| `bar_fill`, `bar_empty` | characters for usage bars |
| `gap` | spaces between art and info |

Colours: `red green yellow blue magenta cyan white`, `bright_*`, `0`-`255`, `#rrggbb`.

## Your own rows and sections

In the config file, `module` lines set what appears and in what order:

    module = group|ME
    module = title
    module = os|Distro
    module = cmd|Editor|echo $EDITOR
    module = group|HARDWARE
    module = cpu
    module = memory|RAM
    module = text|hello there

Once you add a `module` line, only the listed rows are shown.
`group|NAME` sections appear in the `groups` layout.

`cmd` runs shell commands, so read any config from someone else before using it.

## Art

The built-in distro art is original, not the official logos. To use your own,
save it as `~/.config/goodzfetch/logos/<id>.txt` (`<id>` is `ID` in `/etc/os-release`).
Many designs can also go in one `~/.config/goodzfetch/logos.db`, each preceded by a
`==> name.txt <==` line. Pick one with `goodzfetch logo name`.

If this repository includes a `logos.db`, every install method adds it, and it takes
priority over the built-in art. A `logos.db` in your config folder still wins over it.

## Fonts

Emoji icons need an emoji font (Arch: `noto-fonts-emoji`). Nerd icons need a
[Nerd Font](https://www.nerdfonts.com). No icons: `goodzfetch icons off`.

## From Python (pipx/pip install)

    import goodzfetch
    print(goodzfetch.info()["kernel"])

## Uninstall

    rm ~/.local/bin/goodzfetch        # or: pipx uninstall goodzfetch
    rm -r ~/.config/goodzfetch ~/.local/share/goodzfetch

## License

MIT
