# Ship2Ship setup

## What you need to generate

- Archipelago 0.6.9 or newer, from source or installed.
- `ship2ship.apworld`, which every Ship2Ship release has, in the `custom_worlds` folder (or `worlds` for a source
  checkout). That is all: no Ship2Ship install, no `host.yaml` change and no ROMs.

## The bundled generator

The apworld is about 80 MB because it carries Ship2Ship's generator, `comborando`, with the game libraries it loads, for
Windows (x86_64), Linux (x86_64) and macOS (Apple silicon). The first generation on a machine extracts the set for
its system into `ship2ship_cache/<version>-<hash>/<system>` in Archipelago's folder, checks every file against the hash the
apworld records, and runs it from there. Later generations reuse it; a file that no longer matches is extracted again, and
you can delete the folder at any time. Two generations at once are fine.

- **Windows** needs the Microsoft Visual C++ Redistributable (x64), which most PCs have.
- **Linux** needs glibc as new as Ubuntu 24.04's; the other libraries (SDL2, OpenGL's dispatch library and the rest)
  travel in the set.
- **macOS** (Apple silicon only): the set is not tested on a Mac yet.
- **Any other system**, or a Ship2Ship install you would rather use: set the path in `host.yaml`. It is optional and wins
  when set. Without it, a system with no bundled set gets an error that names the system and this setting.

```yaml
ship2ship_options:
  comborando_path: C:/Ship2Ship/comborando.exe
```

`comborando` must stay next to the game libraries it shipped with; generating starts it from that folder.

## Your YAML

Start from `Ship2Ship.yaml`, which every Ship2Ship release has (or create one from the Archipelago launcher's
"Generate Template Options"), and edit it, or fill the options in with Archipelago's own Options Creator. Every number-valued randomizer setting of
both games is an option of its own, named `oot_...` and `mm_...` (for example `oot_shuffle_cows`, `mm_shuffle_shops`),
grouped by game and menu section, with the game's own names and defaults. The allowed Ocarina of Time logic tricks go in
`oot_tricks`, by their name tags (for example `VisCol`). A YAML that leaves an option out gets the game's default.
The `starting_game` option picks the game the file starts in: Ocarina of Time, Majora's Mask or random (Archipelago
draws it from the multiworld's seed).

To start from the settings you already play with, press Randomizer > Archipelago > "Export current randomizer settings
to Archipelago YAML" in Ship2Ship, type your slot name (at most 16 characters) and take the file it writes (the folder
is shown, with an "Open folder" button).

Two advanced blocks, `oot_settings` and `mm_settings`, still take raw setting names as Ship2Ship's seed files store them
(for example `gRandoSettings.ShuffleCows: 1`, copied from the `oot` > `settings` block of a seed file). They are not in
the Options Creator, and what they list overrides the typed options, so a YAML written for 0.3.0 asks for the same seed.
Lists (excluded checks, starting items) cannot be set from Archipelago. OoT No Logic is not supported.

## Generating

Generate as usual. Each Ship2Ship slot starts one `comborando` process, which Archipelago asks about 2,000 to 3,500
times (each answer takes tens of milliseconds), so a solo slot takes two to three minutes and each extra Ship2Ship slot
adds about as much. The output holds the slot's seed as `AP_<seed>_P<n>_<name>.ship2ship.json` next to the usual
`.archipelago` file.

Entrance shuffles can produce layouts nothing can be played in, such as one with nothing reachable at the start.
Like Ship2Ship's own generator, the world then rolls a new layout, up to 30 times, and the log says which attempt it
kept.

## Playing your slot's seed

Start Ship2Ship, go to the file select and either drop `AP_<seed>_P<n>_<name>.ship2ship.json` on the game window or open
Combo > Randomizer and press "Load seed file...". Then start a new Randomizer file as for any seed. A check that holds
another player's item shows "<Player>'s <Item>" and gives nothing; opening it sends the check to the server and shows
"Sent <Item> to <Player>".

## Moving a slot between machines

A save of your slot that connects catches up with what the server already holds for the slot: every check opened from
another save is marked in this one, and the items the seed placed in those checks are given (a toast says "Caught up").
So you can play on the PC, then connect the same slot from a new file on the Steam Deck without moving the save.
Items other players found for you come from the server as usual.

## Connecting

Load the file, then open Settings > Online > Archipelago. Enter the server (`host:port`, for example `localhost:38281`),
the slot name (the file's own slot is filled in) and the password if the room has one, and press Connect. The server and
slot are saved with the file, so it reconnects when it loads; the password is never saved.

- The checks you open are sent as you open them. Ones you opened while offline are sent when you connect.
- Items other players find for you, and your start inventory, are given in the order the server lists them, in whichever
  game they belong to. Closing the game, losing the connection or restarting the server never gives an item twice or
  loses one: the file counts how many of the server's items it has been given.
- Hints that involve your slot (from `!hint` in the console, or another player's about your items or locations) show
  a notification in the game, such as "Hint: Your Hookshot is at Kakariko Well Chest in Zelda's world", and are listed
  under "Archipelago" in the Hint Tracker (Settings > Hint Tracker), open ones first. The server keeps the list, so the
  hints from earlier sessions are there after you reconnect, without a notification.
- A file only syncs with the room it was generated for, as its own slot.
- "Release a game's checks when its boss falls" does nothing in an Archipelago file (it would send other players' items
  at the first boss); the server releases a finished slot by the room's own rule.
- The goal (both final bosses, or the Triforce Piece count) is reported to the server once it is reached.
- Anchor co-op is off in an Archipelago file.
- `ws://` and `wss://` both work. A server on `localhost` or `127.0.0.1` is trusted as it is: a room of your own
  usually has a self-signed certificate. For anything else, such as an archipelago.gg room (`archipelago.gg:12345`), the
  certificate has to chain to a trusted root and be valid for the host you typed. If it is not, the status line and the
  console say "certificate could not be verified" and the reason (the certificate has expired, is self-signed, is
  not for that host, or no trusted root was found), and the client stops there: it does not retry, and it does not fall back to a plain `ws://`
  connection, which it would try next for an address typed without `ws://` or `wss://`. Press Connect to try again; type
  `ws://` before the address to connect to a server that has no TLS. The panel says when a build has no TLS
  support (one made with `-DSHIP2SHIP_AP_TLS=OFF`).
- **Where the trusted roots come from.** Windows: the system's root store. Linux: the system's bundle
  (`/etc/ssl/certs/ca-certificates.crt` and the usual places of other distributions), or `SSL_CERT_FILE` /
  `SSL_CERT_DIR` when they are set. macOS: the roots in `cacert.pem` only. On every system `cacert.pem` beside the game
  (Mozilla's CA list, as published by curl) is trusted too, so a machine with missing roots still reaches archipelago.gg.
- **Testing it.** `Ship2Ship --ap-tls-probe archipelago.gg:443` makes one TLS handshake with these checks and exits with 0
  (verified), 1 (certificate refused) or 2 (no answer). From the AppImage: `Ship2Ship.AppImage --ap-tls-probe
  archipelago.gg:443`. Add `--verify-host example.org` to see the refusal for a wrong host name.
