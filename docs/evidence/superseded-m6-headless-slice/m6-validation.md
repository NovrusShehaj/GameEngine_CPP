# M6 local validation

Date: 2026-11-14T11:12:08.674062+00:00
Platform: Linux-7.2.15-1-omarchy-x86_64-with-glibc2.44

M6 remains In progress; these results validate the headless slice only.

Seven public net/match headers compile individually with g++ -std=c++20 -Werror.
The headless archive contains zero undefined GL/GLFW symbols.

## gcc_release_headless

```text
[testing] running 24 test cases
[ ok ] M6-01: challenge authenticates both endpoints and expires
[ ok ] M6-01: AEAD rejects corruption, replay, wrong channel and wrong direction
[ ok ] M6-01: replay window accepts reordering without moving on failed authentication
[ ok ] M6-01: seeded latency jitter loss and reorder simulator has bounded queues
[ ok ] M6-03: reflection drives delta fields and acked baselines
[ ok ] M6-03: tombstones remove hidden players and new entities require full fields
[ ok ] M6-03: visibility excludes occluded players and spectators require explicit path
[ ok ] M6-04: prediction replays movement and weapon inputs after authority correction
[ ok ] M6-04: clock sync rejects invalid samples and adaptive interpolation handles yaw wrap
[ ok ] M6-05: bounded rewind hits historical target and respects walls without mutating world
[ ok ] M6-06: strict decoding rejects every truncated input and invalid fields
[ ok ] M6-06: rate limit bounds floods, rejects nonfinite time and refills
[ ok ] M6-07: complete match demo replays every hash and rejects truncation and corruption
[ ok ] M6-08: ten bots finish deterministic matches at both rates with scoreboard and economy
[ ok ] M6-02: real ENet reliable and snapshot channels connect and deliver
[ ok ] M6-09: ten encrypted ENet clients finish an authoritative match and agree
[ ok ] M6-06: application dispatcher rejects unauthenticated inputs and expires connections
[ ok ] M6-08: objective plant and defuse require continuous use at the site
[ ok ] M6-02: authenticated RCON and spectator mode are constrained independently
[ ok ] M6-06: authenticated command flooding cannot grant extra movement in one tick
[ ok ] M6-07: demo replays recorded disconnects without retaining the removed player
[ ok ] M6-04: a full prediction queue recovers without introducing a sequence jump
[ ok ] M6-01: authenticated low-order X25519 peer key is rejected
[ ok ] M6-07: recording preserves nonsequential join order and a lobby disconnect
[testing] 0 failing test case(s)
```

## clang_debug_asan_ubsan_lsan

```text
[testing] running 24 test cases
[ ok ] M6-01: challenge authenticates both endpoints and expires
[ ok ] M6-01: AEAD rejects corruption, replay, wrong channel and wrong direction
[ ok ] M6-01: replay window accepts reordering without moving on failed authentication
[ ok ] M6-01: seeded latency jitter loss and reorder simulator has bounded queues
[ ok ] M6-03: reflection drives delta fields and acked baselines
[ ok ] M6-03: tombstones remove hidden players and new entities require full fields
[ ok ] M6-03: visibility excludes occluded players and spectators require explicit path
[ ok ] M6-04: prediction replays movement and weapon inputs after authority correction
[ ok ] M6-04: clock sync rejects invalid samples and adaptive interpolation handles yaw wrap
[ ok ] M6-05: bounded rewind hits historical target and respects walls without mutating world
[ ok ] M6-06: strict decoding rejects every truncated input and invalid fields
[ ok ] M6-06: rate limit bounds floods, rejects nonfinite time and refills
[ ok ] M6-07: complete match demo replays every hash and rejects truncation and corruption
[ ok ] M6-08: ten bots finish deterministic matches at both rates with scoreboard and economy
[ ok ] M6-02: real ENet reliable and snapshot channels connect and deliver
[ ok ] M6-09: ten encrypted ENet clients finish an authoritative match and agree
[ ok ] M6-06: application dispatcher rejects unauthenticated inputs and expires connections
[ ok ] M6-08: objective plant and defuse require continuous use at the site
[ ok ] M6-02: authenticated RCON and spectator mode are constrained independently
[ ok ] M6-06: authenticated command flooding cannot grant extra movement in one tick
[ ok ] M6-07: demo replays recorded disconnects without retaining the removed player
[ ok ] M6-04: a full prediction queue recovers without introducing a sequence jump
[ ok ] M6-01: authenticated low-order X25519 peer key is rejected
[ ok ] M6-07: recording preserves nonsequential join order and a lobby disconnect
[testing] 0 failing test case(s)
```

## existing_headless_cpu

```text
[testing] running 310 test cases
[ ok ] clock runs exact 60Hz steps at 1/60 intervals
[ ok ] clock accumulates two half steps into one update
[ ok ] one second frame runs at most 8 steps and discards the backlog
[ ok ] nonfinite and negative timestamps are ignored
[ ok ] pause freezes simulation and resume does not replay time
[ ok ] configuration clamps invalid values
[ ok ] entity create, destroy, reuse with generation bump
[ ok ] stale handle is rejected after destroy
[ ok ] cross-registry handle is rejected
[ ok ] double destroy is a no-op
[ ok ] component add, get, replace, remove
[ ok ] distinct component types get distinct shared ids
[ ok ] destroying an entity removes its components
[ ok ] system membership follows signature
[ ok ] structural edits during system update are deferred
[ ok ] entity capacity exhaustion throws deterministically
[ ok ] templates work across translation units via component pool sizes
[ ok ] ECSManager is neither copyable nor movable (M1-07)
[ ok ] deferred addComponent stores a move-only component intact (M1-04)
[ ok ] deferred addComponent constructs exactly once (M1-04)
[ ok ] a throwing component constructor leaves the pool intact (M1-05)
[ ok ] a throwing constructor during replacement keeps the old value (M1-05)
[ ok ] removal keeps all remaining components addressable (M1-06)
[ ok ] interleaved add and remove stays consistent (M1-06)
[ ok ] scene creates and destroys entities with transforms
[ ok ] parent-child world matrix composes correctly
[ ok ] setParent rejects cycles and self-parenting
[ ok ] destroying a parent reparents children to root
[ ok ] camera derives view-projection and adapts to viewport
[ ok ] a system with a Transform signature sees scene entities (M1-03)
[ ok ] a {Transform, custom} system matches scene entities (M1-03)
[ ok ] a system can rotate scene transforms (M1-03)
[ ok ] scene transform and registry component agree (M1-03)
[ ok ] hierarchical world matrix composes through the registry (M1-03)
[ ok ] destroying a parent reparents children to root (M1-03)
[ ok ] rotation is stored as a quaternion and survives composition (M2-06)
[ ok ] composed rotations avoid gimbal lock (M2-06)
[ ok ] setRotation normalises the quaternion (M2-06)
[ ok ] world positions keep centimetre precision far from the origin (D-13)
[ ok ] scene world position composes in double precision (D-13)
[ ok ] world matrix caching refreshes only dirty transforms (M2-06)
[ ok ] a moved parent updates descendant world matrices (M2-06)
[ ok ] reparenting dirties the moved subtree (M2-06)
[ ok ] M4-05: double-precision world position composes parent rotation and scale (cached and on-demand)
[ ok ] a camera looking down -Z puts a point in front of it (D-13)
[ ok ] the view matrix is not identity for an offset camera (D-13)
[ ok ] camera-relative model matrix subtracts the camera position (D-13)
[ ok ] an object behind the camera has negative w (D-13)
[ ok ] a degenerate camera direction does not produce NaNs (D-13)
[ERROR] reported
[ ok ] logger levels filter output deterministically
[ ok ] log level names are stable
[ ok ] held key reports down until released (M1-13)
[ ok ] pressed edge fires for exactly one frame (M1-13)
[ ok ] released edge fires for exactly one frame (M1-13)
[ ok ] autorepeat does not re-fire the pressed edge (M1-13)
[ ok ] mouse button edges and position tracking (M1-13)
[ ok ] scroll and raw mouse accumulate within a frame (M1-13)
[ ok ] text input accumulates as UTF-8 and clears per frame (M1-13)
[ ok ] reset clears held state on focus loss (M1-13)
[ ok ] cursor capture requests are consumed once (M1-13)
[ ok ] key codes translate from native values (M1-13)
[ ok ] loop polls before it updates (M1-02)
[ ok ] loop runs a bounded number of steps after a stall (M1-02)
[ ok ] suspension pauses simulation and does not replay time (M1-02)
[ ok ] interpolation stays in range across frames (M1-02)
[ ok ] m4-04 json: canonical write round-trips and preserves member order
[ ok ] m4-04 json: strict parser rejects malformed and hostile input
[ ok ] m4-04 json: shortest float/double lexemes read back bit-identically
[ ok ] m4-04 reflection: built-in registry exposes every serializable component
[ ok ] m4-04 reflection: properties round-trip through JSON and the binary stream
[ ok ] m4-04 reflection: Transform stores unit quaternions bit-for-bit
[ ok ] m4-04 versioning: component data and overrides upgrade across versions
[ ok ] m4-04 versioning: legacy v1 .scene fixture upgrades to the v2 document model
  read failed: duplicate entity id 1
  read failed: entity record needs a positive integer 'id'
  read failed: a prefab document must have exactly one root entity
  read failed: entity 1: parent 9 does not exist in this document
  read failed: entity 2 is its own ancestor
  read failed: entity 1: unknown component 'Warp'
  read failed: entity 1: component 'Light' has no property 'wattage'
  read failed: entity 1: 'overrides' is only valid on prefab instances
  read failed: unknown scene document format 'ge.mystery'
  read failed: entity record has unknown key 'colour'
[ ok ] m4-04 documents: validation rejects malformed documents
[ ok ] m4-04 prefabs: plain level round-trips save/load bit-identically
[ ok ] m4-04 prefabs: instance overrides, removals and additions are captured by diff
[ ok ] m4-04 prefabs: nested prefabs apply overrides inner-to-outer, outermost wins
[ ok ] m4-04 prefabs: cycles, missing prefabs and stale overrides are handled
  2,000 entities: instantiate 2.8 ms, capture 4.6 ms, 320804 bytes
[ ok ] m4-04 prefabs: 2,000-entity level captures and reloads deterministically
[ ok ] m5-01 layer bits and the default collision matrix
[ ok ] m5-01 query filter ignores listed user data
[ ok ] m5-01 body creation rejects invalid input and reports why
[ ok ] m5-01 body ids are stable and destroying one is idempotent
[ ok ] m5-01 a dynamic body falls under gravity and lands on the ground
[ ok ] m5-01 a static body does not move under gravity
[ ok ] m5-01 a kinematic body ignores gravity but moves when teleported
[ ok ] m5-01 stepMultiple runs exactly the requested number of steps
[ ok ] m5-01 identical worlds stepped identically produce identical state hashes
[ ok ] m5-01 a world rebuilt with the same bodies hashes the same before stepping
[ ok ] m5-01 interpolation blends between the last two fixed steps
[ ok ] m5-01 teleporting a body resets its interpolation history
[ ok ] m5-01 ray cast finds the closest body and reports its entity
[ ok ] m5-01 ray cast misses when nothing is in the way
[ ok ] m5-01 ray cast respects the layer mask and the ignore list
[ ok ] m5-01 rayCastAll returns every hit sorted by distance
[ ok ] m5-01 overlap and point queries find bodies by shape
[ ok ] m5-01 shape cast reports the first blocking surface
[ ok ] m5-01 buildFromScene creates one body per collider and syncs transforms back
[ ok ] m5-01 trigger colliders become sensors that do not push
[ ok ] m5-01 debug lines cover dynamic bodies and optionally static ones
[ ok ] m5-01 contact events are cleared at the start of each step
[ ok ] m5-01 a tiny body budget reports exhaustion instead of overrunning
[ ok ] m5-01 an invalid fixed step falls back to 60 Hz
[ ok ] m5-02 a spawned character settles on the floor
[ ok ] m5-02 spawning without a physics world fails cleanly
[ ok ] m5-02 walking accelerates toward the walk speed and stops when released
[ ok ] m5-02 sprinting is faster than walking and crouching is slower
[ ok ] m5-02 a diagonal input is not faster than a straight one
[ ok ] m5-02 a jump reaches approximately the configured height and lands
[ ok ] m5-02 a jump is refused while airborne
[ ok ] m5-02 coyote time lets a jump fire just after walking off a ledge
[ ok ] m5-02 a jump buffer fires when the press lands just before touchdown
[ ok ] m5-02 releasing the jump key early shortens the hop
[ ok ] m5-02 air control steers a jump without exceeding the air speed cap
[ ok ] m5-02 a character in the air does not stop dead
[ ok ] m5-02 crouching shrinks the capsule and lowers the eye
[ ok ] m5-02 crouching under a low ceiling is refused when standing up would collide
[ ok ] m5-02 a crouched character moves at the crouch speed
[ ok ] m5-02 a character steps up a low ledge instead of being blocked
[ ok ] m5-02 a character is blocked by a ledge taller than the step-up height
[ ok ] m5-02 a walkable slope is climbed and a too-steep one is not
[ ok ] m5-02 teleporting moves the character and clears its velocity
[ ok ] m5-02 live config changes take effect
[ ok ] m5-02 eye position tracks the capsule and the crouch offset
[ ok ] m5-02 a character standing on a dynamic body reports it as ground
[ ok ] m5-02 a character cannot walk through a wall
[ ok ] m5-03 an action reports held, pressed and released edges
[ ok ] m5-03 an unknown action reads as a zeroed state
[ ok ] m5-03 heldSeconds accumulates while an action is held
[ ok ] m5-03 an action with several sources is held when any is held
[ ok ] m5-03 a keyboard axis pair produces -1, 0 and +1
[ ok ] m5-03 an analog axis passes the stick value through
[ ok ] m5-03 a gamepad axis direction works as a button
[ ok ] m5-03 an axis deadzone zeroes the centre and rescales the rest
[ ok ] m5-03 an exponential curve gives finer control near the centre
[ ok ] m5-03 a one-sided curve clamps to [0, 1]
[ ok ] m5-03 a curve scale multiplies the result
[ ok ] m5-03 a non-finite axis value reads as zero
[ ok ] m5-03 a context gates its bindings
[ ok ] m5-03 an action whose context is popped reports released
[ ok ] m5-03 pushing the same context twice does not duplicate it
[ ok ] m5-03 clearing contexts deactivates every gated binding
[ ok ] m5-03 rebinding an action replaces its sources
[ ok ] m5-03 unbinding a source removes it from every action and axis
[ ok ] m5-03 unbinding an action or axis removes it entirely
[ ok ] m5-03 a mapping round-trips through serialize and deserialize
[ ok ] m5-03 deserialize rejects malformed input without changing the mapping
[ ok ] m5-03 source names round-trip through the parser
[ ok ] m5-03 mouse look is scaled by sensitivity and can be inverted
[ ok ] m5-03 a gamepad stick contributes to look at a frame-rate independent rate
[ ok ] m5-03 the default shooter mapping binds the expected actions
[ ok ] m5-03 the default mapping's menu actions are gated by the Menu context
[ ok ] m5-03 an out-of-range source code is ignored rather than indexing out of bounds
[ ok ] m5-03 binding with an empty name is ignored
[ ok ] m5-03 a negative delta time does not corrupt heldSeconds
[ ok ] m5-04 a valid skeleton builds and exposes its hierarchy
[ ok ] m5-04 an invalid skeleton is rejected with a reason
[ ok ] m5-04 a clip builds and validates against its skeleton
[ ok ] m5-04 the rest pose produces identity skinning matrices
[ ok ] m5-04 a posed skeleton produces non-identity matrices for the moved joint
[ ok ] m5-04 jointTransform reports model-space positions along the chain
[ ok ] m5-04 playing a clip advances its time and loops
[ ok ] m5-04 a non-looping clip clamps at its end
[ ok ] m5-04 clip speed scales playback
[ ok ] m5-04 a negative delta time does not move the clip backwards past zero
[ ok ] m5-04 a two-clip blend at 50/50 lands between the two poses
[ ok ] m5-04 blend weights are normalized
[ ok ] m5-04 a zero-weight blend falls back to the rest pose
[ ok ] m5-04 a state machine enters a state and follows a condition
[ ok ] m5-04 a transition from any state fires regardless of the current one
[ ok ] m5-04 a self-transition is refused unless it is allowed
[ ok ] m5-04 setState on an unknown state fails without changing the current one
[ ok ] m5-04 an additive layer adds on top of the base pose
[ ok ] m5-04 an additive layer at zero weight changes nothing
[ ok ] m5-04 an additive layer's weight can be changed and it can be removed
[ ok ] m5-04 root motion is extracted and removed from the pose
[ ok ] m5-04 root motion is not extracted unless it is enabled
[ ok ] m5-04 two-bone IK bends the arm toward its target
[ ok ] m5-04 two-bone IK at zero weight leaves the pose alone
[ ok ] m5-04 two-bone IK with an unknown joint is ignored
[ ok ] m5-04 aim IK turns the head toward its target
[ ok ] m5-04 clearIK removes every chain
[ ok ] m5-04 an event track fires on its rising edge
[ ok ] m5-04 an event that never crosses its threshold never fires
[ ok ] m5-04 a player with no skeleton is inert rather than crashing
[ ok ] m5-04 playing a null clip is refused
[ ok ] m5-04 clear resets the player to the rest pose
[ ok ] m5-05 bus names round-trip
[ ok ] m5-05 the null backend runs silently and refuses to decode
[ ok ] m5-05 a system with no backend mixes silently rather than failing
[ ok ] m5-05 playing a clip starts a voice that produces audio
[ ok ] m5-05 a non-looping voice stops at the end of its clip
[ ok ] m5-05 a looping voice keeps playing
[ ok ] m5-05 stopping a voice silences it
[ ok ] m5-05 stopAll and stopBus clear the right voices
[ ok ] m5-05 playing an unknown clip is refused with a reason
[ ok ] m5-05 playing a clip with no samples is refused
[ ok ] m5-05 a bus gain scales every voice on it
[ ok ] m5-05 muting a bus silences it and unmuting restores it
[ ok ] m5-05 muting the master bus silences everything
[ ok ] m5-05 a bus gain is clamped to a sane range
[ ok ] m5-05 a 3D voice attenuates with distance
[ ok ] m5-05 an inverse attenuation model falls off monotonically
[ ok ] m5-05 a 2D voice does not attenuate with distance
[ ok ] m5-05 a directional voice is quieter behind it
[ ok ] m5-05 occlusion muffles a voice behind a wall
[ ok ] m5-05 a trigger volume does not occlude a sound
[ ok ] m5-05 a non-occludable voice ignores geometry
[ ok ] m5-05 the voice limit is enforced and a low-priority voice is stolen
[ ok ] m5-05 a low-priority voice cannot steal a high-priority one
[ ok ] m5-05 music plays on the music bus and reports as playing
[ ok ] m5-05 music is never stolen by gameplay sounds
[ ok ] m5-05 cross-fading music fades the old track out and the new one in
[ ok ] m5-05 the limiter keeps a loud mix under the ceiling
[ ok ] m5-05 a stereo clip plays into a stereo output
[ ok ] m5-05 a spatialized voice pans toward its side
[ ok ] m5-05 pitch changes the playback rate
[ ok ] m5-05 mixBlock is const and does not advance playheads
[ ok ] m5-05 a negative delta time does not corrupt the mixer
[ ok ] m5-05 the listener position is clamped to a usable basis
[ ok ] m5-08 teams are hostile only when they differ and neither is neutral
[ ok ] m5-08 the humanoid hitbox set has a head with a damage multiplier
[ ok ] m5-08 state and kind names round-trip
[ ok ] m5-08 damage reduces health and reports the result
[ ok ] m5-08 lethal damage kills and clamps health at zero
[ ok ] m5-08 armour absorbs a fraction of damage before health
[ ok ] m5-08 armour that runs out stops absorbing
[ ok ] m5-08 explosive damage can bypass armour
[ ok ] m5-08 a friendly hit is ignored
[ ok ] m5-08 a dead or invulnerable target takes nothing
[ ok ] m5-08 non-positive and non-finite damage is ignored
[ ok ] m5-08 healing and armour are clamped to their maxima
[ ok ] m5-08 healthFraction reports the remaining share
[ ok ] m5-08 damageEntity routes through the ECS and calls the death callback
[ ok ] m5-08 a weapon fires, consumes ammo and starts its cooldown
[ ok ] m5-08 a reload moves rounds from the reserve to the magazine
[ ok ] m5-08 a reload with a full magazine or no reserve is refused
[ ok ] m5-08 a semi-auto weapon fires once per press
[ ok ] m5-08 an automatic weapon fires while held
[ ok ] m5-08 a burst weapon fires its burst then stops
[ ok ] m5-08 an empty weapon cannot fire
[ ok ] m5-08 damage falls off with distance
[ ok ] m5-08 a hitscan shot resolves against a target and deals damage
[ ok ] m5-08 a shot that misses reports no hit
[ ok ] m5-08 a wall blocks a shot at a target behind it
[ ok ] m5-08 a shotgun fires several pellets
[ ok ] m5-08 a projectile sweeps and hits what is in its path
[ ok ] m5-08 a projectile expires after its lifetime
[ ok ] m5-08 a game mode starts, spawns the player and reaches Playing
[ ok ] m5-08 a game mode with no player spawn fails cleanly
[ ok ] m5-08 the player can switch weapons
[ ok ] m5-08 the aim direction follows yaw and pitch
[ ok ] m5-08 firing the player's weapon damages a target and scores a kill
[ ok ] m5-08 a kill target ends the game in victory
[ ok ] m5-08 the player dying ends the game
[ ok ] m5-08 a paused game does not step
[ ok ] m5-08 a health pickup heals the player and respawns
[ ok ] m5-08 a pickup out of range is not collected
[ ok ] m5-08 an ammo pickup tops up the reserve
[ ok ] m5-08 a weapon pickup grants a weapon the player does not have
[ ok ] m5-08 a trigger fires Enter once and Exit when the player leaves
[ ok ] m5-08 an AI agent needs a health component to be registered
[ ok ] m5-08 an AI agent sees the player in the open and chases
[ ok ] m5-08 an AI agent cannot see the player through a wall
[ ok ] m5-08 an AI agent in attack range fires and damages the player
[ ok ] m5-08 a dead AI agent stops acting
[ ok ] m5-08 a static game module receives its hooks
[ERROR] GameModuleHost: /nonexistent/module.so: cannot open shared object file: No such file or directory
[gecook] Done: total=10 cooked=10 restored=0 skipped=0
[gecook] Check: 10/10 up-to-date, 0 stale
[gecook] Verified 10 cooked asset(s): OK
[ ok ] m5-08 the module host refuses a missing library with a reason
[ ok ] m5-08 the module host refuses to reload when nothing is loaded
[ ok ] m5-08 the module ABI version is part of the contract
[ ok ] m5-08 a game mode steps headless with no input
[ ok ] m5-08 footsteps fire while walking and stop when standing
[ ok ] m5-09 a scene captures into a save and restores into a new scene
[ ok ] m5-09 a light component's values survive the round trip
[ ok ] m5-09 gameplay state survives the round trip
[ ok ] m5-09 a save round-trips through JSON byte-identically
[ ok ] m5-09 restoring replaces the existing world rather than merging
[ ok ] m5-09 an unsupported save version is refused with a reason
[ ok ] m5-09 a non-save file is refused
[ ok ] m5-09 an unknown component is skipped with a warning, not a failure
[ ok ] m5-09 a component newer than this build is refused
[ ok ] m5-09 a save writes to a file and reads back
[ ok ] m5-09 reading a missing file fails with a reason
[ ok ] m5-09 writing to an unwritable path fails with a reason
[ ok ] m5-09 save slots write, list, read and erase
[ ok ] m5-09 a corrupt slot is listed as unreadable rather than hidden
[ ok ] m5-09 a slot path is derived from the index
[ ok ] m5-09 an empty scene saves and restores
[ ok ] m5-09 a malformed entity record is refused
[ ok ] m5-09 a component missing its version is refused
[ ok ] m5-09 a save with no entities array is refused
[ ok ] M4-01: FIPS 180-4 SHA-256 vectors and hex round-trip
[ ok ] M4-01: AssetGuid deterministic path derivation, parsing, and stability
[ ok ] M4-01: .meta sidecar canonical serialization, round-trip, and validation
[ ok ] M4-01: AssetDatabase preserves GUID across asset rename/move and rejects duplicate GUIDs
[ ok ] M4-01: AssetDependencyGraph topological ordering, invalidation cascade, and cycle detection
[ ok ] M4-02: gecook cooks all 6 asset types deterministically with incremental & cascade cache
[ ok ] M4-02: glTF 2.0 scene offline cooking and KTX2 / HDR texture cooking
[ ok ] M4-03: AssetHandle reference counting, copy/move semantics, and zero-ref GC
[ ok ] M4-03: PakArchive deterministic .gepak build, concurrent JobSystem reads, overlays & corruption checks
[ ok ] m4-05 exit gate: a level built entirely in the editor saves and reloads bit-identically
[ ok ] m4-05 undo and redo restore the exact document text at every step
[ ok ] m4-05 dirty tracking, drag merging and the command budget
[ ok ] m4-05 prefab override state, revert, and self-containment refusal
[ ok ] m4-05 reparent keeps the world transform
[ ok ] m4-05 play-in-editor simulates a copy and leaves the edit scene untouched
[ ok ] m4-05 viewport picking hits meshes, model nodes and icon entities
[ ok ] m4-05 gizmo drags translate, rotate and scale along the grabbed handle
[ ok ] m4-05 editor camera focus, orbit and dolly keep the pivot
[ ok ] m4-05 asset browser lists and filters project assets; watcher sees edits
[testing] 0 failing test case(s)
```

## clang_tidy

```text
[1/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/transport.cpp.
[2/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/security.cpp.
[3/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/protocol.cpp.
[4/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/simulation.cpp.
[5/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/session.cpp.
[6/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/net/demo.cpp.
[7/7] Processing file /home/nov/Github/GameEngine_CPP/engine/src/gameplay/competitive_match.cpp.
```

## crypto_clang_tidy

```text
(clean; no diagnostics)
```

## demo_clang_tidy

```text
(clean; no diagnostics)
```

## installed_consumer

```text
[1/2] Building CXX object CMakeFiles/consumer.dir/main.cpp.o
[2/2] Linking CXX executable consumer
```
