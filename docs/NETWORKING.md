# Capstone A: networking, the match, and the client (M6)

Capstone A is a 5v5 round-based shooter on an original map, played over the
network against a dedicated server. This page covers what runs, how to run it,
and how the parts fit. Measured results and the open exit gates are in section
8.7 of the implementation plan; the design decisions are in ADR 0017 and ADR 0018.

## Programs

| Program | Build | What it is |
| --- | --- | --- |
| `geserver` | headless and windowed | The dedicated server: 64 or 128 Hz, bots, console, RCON, map rotation, demos |
| `geclients` | headless and windowed | 1–10 scripted network players (full encrypted clients driven by the bot brain) |
| `gedemo` | headless and windowed | Verifies a recording by deterministic replay |
| `gefps` | windowed only | The graphical client: play, spectate, replay viewer, benchmark |

All four read the cooked content pak `capstone.gepak`, which the build cooks
from `games/capstone_fps/content` with `gecook` (D-12) and places next to the
executables. Without `GAMEENGINE_BUILD_TOOLS` the programs still build, and
take `--content PATH`.

```sh
cmake --preset headless && cmake --build --preset headless          # server, bots, demos, tests
cmake --preset dev-release && cmake --build --preset dev-release    # adds gefps
ctest --test-dir build/headless -L network --output-on-failure
```

OpenSSL 3 (headers and libcrypto) comes from the platform. ENet 1.3.18 (MIT) is
fetched at commit `2662c0de09e36f2a2030ccc2c528a3e4c9e8138a` and linked privately.

### Accounts and identity

Every player has an account: an id and its own 256-bit key. The server reads
them from a file (`<id> <64 hex>` per line, `#` comments). The server proves an
Ed25519 identity during the handshake; give clients its public key (printed as
`identity=` when the server starts) with `--server-key` to pin it.

```sh
python3 -c "import secrets; [print(i, secrets.token_hex(32)) for i in range(1, 11)]" > accounts.txt
export GE_SERVER_KEY=$(openssl rand -hex 32)   # stable identity; omit for a random one per run
export GE_RCON_KEY=$(openssl rand -hex 32)     # optional; enables RCON
build/headless/games/capstone_fps/geserver --accounts accounts.txt --bots --allow-spectators
build/dev-release/games/capstone_fps/gefps --accounts accounts.txt --account 1 --server-key <identity>
```

`geserver --help` lists every option: `--map` (repeatable: the rotation),
`--tick-rate 64|128`, `--bots` (bots fill empty slots; a joining player replaces
one), `--players N` (humans needed to start without bots), `--rounds`,
`--round-seconds`, `--buy-seconds`, `--allow-spectators`,
`--spectator-delay S`, `--kbps` (per-client downstream budget, default 60),
`--record PREFIX`, `--exit-after-match`, `--bind`, `--port`.

The console reads stdin on its own thread (`status`, `players`, `nextmap`,
`map PATH`, `kick ID`, `shutdown`); SIGINT and SIGTERM shut down gracefully.
RCON runs the same commands over the encrypted reliable channel:
`rpc("rcon <64-hex admin key> status")`. Players keep their slot for 60 s
after a disconnect; reconnecting with the same account resumes it.

### Playing

`gefps --connect HOST:PORT --accounts FILE --account ID` (or `--key HEX`).
WASD move, mouse look, left button fire, R reload, 1/2 primary/secondary,
E plant or defuse (hold), Space jump, Ctrl crouch, Shift walk, B buy menu,
Tab scoreboard, F3 net graph, Escape pause. Dead players watch their living
teammates (click to switch). `--spectate` joins as a spectator; `--demo FILE`
opens the replay viewer (Space pause, arrows seek 5 s and change speed, click
next player, V first/third person, F free camera). `--quality competitive|high`,
`--render-size WxH` (a fixed 3D resolution scaled to the window),
`--no-vsync`, and `--benchmark SECONDS --json FILE` (frame times, GPU pass
times and CPU sections) with `--autoplay` (the bot brain plays the local player).

## Content

`switchyard` (80 × 56 m: a warehouse with a mid corridor, container lanes,
spawns west and east, the bomb site in the north-east plaza with a raised
catwalk) and `depot` (a compact second map for rotation) are ordinary M4 level
documents. They were authored through geeditor's automation console; the
scripts are in `content/authoring/` and replay with
`geeditor --headless --project games/capstone_fps/content --script ...`.
Static box colliders are the solid world; `SpawnPoint` components tagged
`spawn` (team 1 or 2) are the spawns, `waypoint` (team 0) the bot navigation
nodes; a `TriggerVolume` tagged `bombsite` is the objective. The server and every
client build their Jolt world from the same cooked data in the same order, and
the server's welcome carries a hash of it: a client with different map data
refuses to play.

## Protocol (version 2)

- **Transport.** ENet behind `INetTransport`: a reliable ordered channel
  (handshake, RPC, welcome, clock) and an unreliable sequenced one (inputs,
  snapshots, acks). Datagrams are at most 1200 bytes; ENet's peer count,
  waiting data and per-peer queues are bounded.
- **Handshake.** `hello` (account id, fresh X25519 key) → `challenge` (server
  X25519 key, Ed25519 identity, a signature over the transcript, and an HMAC
  under the account's key) → `proof` (an HMAC under the account's key). Traffic
  keys come from the X25519 secret, the transcript and the account key, one per
  direction; ephemeral secrets are erased after derivation. An unknown account
  receives a decoy challenge of the same shape, so accounts are not enumerable.
- **Records.** ChaCha20-Poly1305 with a per-channel, per-direction sequence in
  the nonce and a 64-packet replay window that moves only after authentication.
- **Inputs.** Each packet carries the newest command and up to three before it
  (`InputBundle`), so a command is lost only if four consecutive packets are.
  A command is intent only: movement axes, yaw and pitch in 1/65536 turns,
  buttons, and the tick the client was rendering other players at. The server
  accepts at most 32 queued commands, applies one per tick (two while draining
  a backlog, never more than the tick rate over time), and skips a command
  that never arrives after a quarter second, announcing the skip (below).
- **Decoders** consume the whole packet, reject trailing data, out-of-range
  values, unknown flags and unordered or duplicate ids, and publish nothing on
  failure. RPC text is bounded printable ASCII.

## Simulation, prediction and lag compensation

- **One pawn step for server and client** (`gameplay::stepPawn`). Movement is
  the M5 Jolt `CharacterController` (restore the pawn's full motion state,
  update, capture) colliding with the static map; weapons are M5
  `WeaponState`s. Yaw and pitch arrive as integer turn units and are converted
  with a fixed polynomial; spread uses an integer RNG; recoil decays by
  multiplication. Jolt is built `CROSS_PLATFORM_DETERMINISTIC`.
- **Prediction errors are measured, not estimated.** The owner receives its
  exact pawn state (`NetOwner`, raw bits) with the sequence of the last command
  the server applied. If it differs from what the client predicted after that
  command, that is a correction. The server bumps a per-player epoch whenever it
  overrides the pawn outside the command stream (spawn, death, buy, freeze,
  a skipped command), so a correction with an unchanged epoch is a real
  desynchronization and is counted as a prediction error.
- **Remote players** are interpolated behind the newest snapshot by an adaptive
  delay (two snapshot intervals plus four times the smoothed jitter, 35–250 ms)
  and never extrapolated. The render time, in server ticks, is stamped into
  every command.
- **Lag compensation.** After every tick the server records each living
  player's animated hitboxes: eleven capsules posed by the humanoid rig from
  speed, crouch, gait phase and aim pitch (head ×4, stomach ×1.25, chest and
  arms ×1, legs ×0.75). A shot is traced against the capsules interpolated to
  the shooter's claimed view time, clamped to the 200 ms window, and the static
  world occludes it. Damage resolves through the M5 `applyDamage` (armour,
  team check). The rig is procedural forward kinematics because the runtime
  cannot load an ozz clip yet (ADR 0018); the client draws exactly these
  capsules.

## Replication

- **Schema over reflected components** (`net::ReplicationSchema`). Any
  component registered with the M4 reflection registry can be replicated by
  naming its properties and a codec per property (`Exact32`, `Fixed` with a
  scale, `Angle16`, `Integer`, `Bool`) and an audience (everyone, team, owner).
  Capstone A replicates `NetPawn` (everyone), `NetVitals` (team), `NetOwner`
  (owner only), `NetScore` and `NetMatch` (everyone).
- **Deltas** are bit-packed against the newest snapshot the client
  acknowledged: changed fields only, zigzag deltas, XOR for raw bits, tombstones
  for removed entities. A client that sends no commands (a spectator)
  acknowledges with an `Ack` message.
- **Bandwidth is scheduled.** Each connection has a byte budget per snapshot
  derived from `--kbps`. Changed entities are sent in priority order (closer, in
  view and enemy rank higher); an entity that does not fit is deferred, and its
  priority accumulates until it is sent. The record of what was sent keeps its
  old value, so the next snapshot carries the difference again. The match and
  the viewer's own pawn are always sent, and the single top-priority entity goes
  out even if it alone exceeds the budget.
- **Relevance.** Teammates are always sent. An enemy is sent only when a ray
  from the viewer's eye reaches its head, chest, pelvis or knees, now or a tenth
  of a second ahead, or it is within 3 m. A dead viewer sees what its living
  teammates see. Spectators receive everything, delayed by `--spectator-delay`
  (the kill feed too).
- **Convergence check.** At the end of a run each client reports the sequence
  and hash of its last decoded world; the server compares them with what it
  recorded as sent under that sequence.

## The match

Five a side, attackers west, defenders east. Buy time (frozen), then the live
round: elimination, time running out (defenders win), plant (3 s holding use
inside the site) and defuse (5 s within 1.6 m), detonation after 40 s. First to
`--rounds` wins. Economy: $800 start, kill rewards by weapon, $3250 per round
won ($3500 by the objective), $1400 per round lost plus $500 per consecutive
loss up to four, $300 for the planter. Weapons: pistol (default), SMG ($1250),
shotgun ($1200), rifle ($2700); armour $650. Survivors keep their weapons.
Bots buy at the start of each round, path over the map's waypoint graph to the
site or to a hold position near it, react after 0.2–0.45 s, aim with decaying
error, and plant and defuse. Players and bots pass through one another (there
is no player-to-player collision; ADR 0018).

## Demos

`--record PREFIX` writes `PREFIX.<n>.gedemo` per map. A recording stores the
roster changes, the start, and every tick's applied purchases, commands (bots
included) and overrides, each followed by the resulting state hash; every frame
also carries a checksum. Playback re-runs the real match code and fails on the
first divergent hash, on a corrupted frame, and on truncation. The viewer keeps
a checkpoint every five seconds for seeking. Recordings replay on the same build
the server ran; cross-compiler replay is not guaranteed.

## Measurement tools

```sh
python3 scripts/run_network_match.py --build build/headless --tick-rate 64 --json match-64.json
python3 scripts/run_network_match.py --build build/headless --tick-rate 128 --json match-128.json
python3 scripts/run_protocol_fuzz.py --build build/fuzz --cpu-seconds 3600 --jobs 4 --json fuzz.json
python3 scripts/run_server_soak.py --build build/headless --seconds 86400 --json soak-24h.json
build/dev-release/games/capstone_fps/gefps --connect 127.0.0.1:7777 --accounts accounts.txt \
    --account 1 --autoplay --render-size 1920x1080 --benchmark 30 --json fps.json
```

`run_network_match.py` plays a full match (first to five, 105 s rounds by
default) between `geserver` and ten `geclients` through a UDP proxy below ENet
that adds 100 ms round trip, ±10 ms jitter, 2% loss and 5% reordering to every
datagram, ENet's acknowledgements and retransmissions included. It fails unless
every client finishes with zero prediction errors and a matching world, the
maximum server tick is under 2 ms, and every client's average downstream on
the wire (IPv4/UDP framing and retransmissions included) is under 64 kbit/s.
On a single machine the ten clients and the proxy compete with the server for
CPU, which a deployment does not do: `--server-cpus 0 --load-cpus 1-3,5-7`
(Linux) puts them on disjoint CPUs, and the report records the placement. The
server's final JSON lists up to 64 ticks over 2 ms with their poll, simulate,
snapshot and flush times and the thread's CPU time for the tick (`cpu_ms`); a
`cpu_ms` far below the wall time means the thread was waiting for a CPU, not
working. `docs/evidence/m6-tick-isolation/` holds a benchmark of the same tick
work in one process, run with and without sleeping between ticks.
`run_server_soak.py` runs one persistent server with bots and real clients
through map rotations, samples RSS and fails on any early exit, an unclean
shutdown, or memory drift; it rewrites its report every five minutes.
`run_protocol_fuzz.py` budgets measured child CPU time, not wall time.

## Known limitations

- No player-to-player collision, no voice or text chat, no matchmaking: an
  accounts file is the identity service.
- No stateless address cookie below ENet: ENet allocates a peer (bounded at 32)
  before the application handshake.
- Determinism across compilers and platforms is required for exact prediction
  between a client and a server built differently. It is measured only between
  GCC and Clang on Linux x86-64 (plan, section 8.7); Windows is unbuilt.
- The HUD is drawn with Dear ImGui, and the hitbox rig is procedural, because
  the M5 RmlUi layer and the M5 animation runtime cannot be used as built
  (ADR 0018).
