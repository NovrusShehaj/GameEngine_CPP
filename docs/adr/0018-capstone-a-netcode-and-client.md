# ADR 0018: Capstone A netcode, replication, and client

- **Status:** Accepted
- **Date:** 2026-11-14
- **Decision IDs:** D-07, D-10, D-11, D-12, D-13
- **Milestones:** M6-01 … M6-09
- **Supersedes:** the ground-plane simulation of ADR 0017 (its transport, AEAD and
  demo-recording decisions stand, extended here)

## Context

ADR 0017 shipped a networking slice over a two-dimensional match on integer
millimetres. Capstone A needs the M5 systems: Jolt character movement, M5
weapons and damage, animated hitboxes, a 3D map, and a rendered client. It also
needs the netcode to stay measurable. "No desync" must be a count, not a
belief, and bandwidth must be bounded by construction.

## Decision

1. **One deterministic pawn step.** The server and a predicting client run the
   same `gameplay::stepPawn`. It restores the pawn's full `CharacterMotion` into
   a scratch `CharacterController`, updates it, and captures the result.
   Restoring also rebuilds Jolt's contact set at the restored position, so the
   step depends only on state, command and the static map. Yaw and pitch are
   integer turn units converted by a fixed polynomial, not the C library.
2. **Prediction errors are counted.** The owner receives its exact pawn state
   and the last applied command's sequence. The server bumps a per-player epoch
   for every override outside the command stream: spawn, death, buy, freeze,
   or a skipped command. A mismatch with an unchanged epoch is a prediction
   error.
3. **Commands are redundant, paced and bounded.** Each packet repeats the three
   previous commands. The server applies one command per tick, and two while
   draining a backlog, but never more than the tick rate over time (a token
   bucket). After a quarter second it skips a hole and announces it through the
   epoch. Clients pace their commands from the server's reported queue depth.
4. **Replication is a schema over reflected components.**
   - Fields are quantized per codec and given an audience (everyone, team,
     owner).
   - Deltas are bit-packed against ACKed baselines.
   - Each connection has a byte budget. Priority accumulates while an entity
     waits, and the record of what was sent keeps the old value, so deferral
     never loses an update.
   - Relevance is line of sight from the viewer's eye, or a living teammate's
     eye for a dead viewer, to four body points now and 100 ms ahead.
     Teammates, the match and the scoreboard are always relevant.
   - Spectators receive the world and the kill feed delayed.
5. **Hitboxes are animated and drawn as they are tested.**
   - Eleven capsules come from a procedural forward-kinematics rig: locomotion
     blended by speed and crouch, a gait phase, and aim pitch.
   - The server keeps 200 ms of history and traces each shot at the claimed
     view time, clamped to that window.
   - The client draws exactly these capsules.
   - The rig is procedural, not M5-04's ozz `AnimationPlayer`. When this ADR
     was written the runtime could not construct an ozz skeleton or clip: the
     only builder lived in `tools/importers` (D-12) and there was no cooked
     animation format. R5-01 has since added `.geskel`/`.geclip` and runtime
     builders, so the runtime *can* load an animation; this rig stays because
     the hitbox path must be a pure function of replicated state, and a cooked
     clip is not. Migrating the visual body to `AnimationPlayer` while keeping
     this rig authoritative is the remaining M5-04 work.
6. **Maps are authored levels, cooked.**
   - Maps are geeditor level documents, cooked by `gecook` into a pak at build
     time.
   - The server and the clients build the static Jolt world from the same
     cooked data, in the same order.
   - The welcome message carries a content hash, and a client with different
     map data refuses to play.
7. **Identity is per account, and the server is pinnable.**
   - Each player has their own key.
   - The server signs the handshake transcript with Ed25519, and clients may
     pin its public key.
   - An unknown account receives a decoy challenge.
8. **Demos record what was applied.**
   - A recording holds roster changes, the start, and each tick's purchases,
     commands and overrides, plus a state hash per tick and a checksum per
     frame.
   - Playback re-runs the match code.
   - Checkpoints every five seconds make seeking cheap.
9. **The HUD uses Dear ImGui draw lists, a deviation from D-07.** M5-07's
   `GameUI` never initializes RmlUi: there is no `Rml::Initialise`, no system
   interface, no font asset and no data model, so it cannot draw. Moving the
   HUD to RmlUi is part of fixing M5-07.
10. **Players do not collide with each other.** With player collision, a client
    would predict against interpolated, past positions of others, and every
    contact would become a correction. Bots walk per-bot lanes beside shared
    routes so they do not stack.

## Consequences

- Prediction, convergence and bandwidth are gates the tooling can fail:
  - `run_network_match.py` fails a run on any prediction error, any world a
    client decoded that differs from what the server sent, a server tick of
    2 ms or more, or 64 kbit/s or more of downstream for any client, measured
    on the wire.
  - The in-process tests cover the same properties under a seeded
    latency/jitter/loss/reorder simulator, including a forced command hole.
- Exact prediction across differently built endpoints depends on
  floating-point determinism across compilers and platforms. Jolt and the pawn
  step avoid non-portable operations, but this is verified only for GCC with
  Clang on Linux x86-64, and Windows is unbuilt.
- The HUD and the hitbox rig carry two M5 debts, recorded in the plan: a
  working RmlUi path, and a cooked animation format with a runtime loader.
- Map data is the source of truth for collision, so an editor change to a map
  changes its hash. Old demos then refuse to replay, which is the intent.
