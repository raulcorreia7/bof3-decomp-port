# Shared RetroAchievements integration

Status: proposed. This document does not enable network calls or achievement submissions.

## Scope

Use the official [rcheevos](https://github.com/RetroAchievements/rcheevos) client with the existing
Breath of Fire III achievement sets, subject to the
[RetroAchievements native port policy](https://docs.retroachievements.org/general/recomps-and-decomps).
Only casual mode is supported by that policy. Immediately disable hardcore after creating the
client, never enable it, and do not submit leaderboard entries. Do not implement achievement
conditions locally.

| Edition / target                   | Integration                                                                                                  |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| Matching decomp / Classic PS1      | Unchanged retail binaries; use an RA-compatible emulator when applicable                                     |
| Classic native                     | Optional host-side achievement adapter; no engine feature layer dependency                                   |
| Enhanced native / capable consoles | Same client, host services and compatibility memory adapter                                                  |
| Enhanced original PS1              | No required network or rcheevos code; only an independently validated host/emulator integration if available |
| Reborn                             | Same client with a semantic compatibility memory projection; unsupported reads must not fabricate data       |

All integration must be opt-in and removable at build time. An unsupported platform must build and
play without an achievement service.

## Boundaries and reuse

```mermaid
flowchart TD
    Classic[Classic host] --> RA[Shared optional RA service]
    Enhanced[Enhanced host] --> RA
    Reborn[Reborn host] --> RA
    RA --> Client[rcheevos rc_client]
    Client --> Memory[Read-only compatibility memory]
    Memory --> Legacy[Legacy machine + generated native address map]
    Memory --> Semantic[Reborn semantic projection]
    Client --> Http[Platform HTTPS adapter]
    RA --> Credentials[Platform token store]
    RA --> Events[Optional presentation / notifications]
```

The service is a host/session observer, not part of game logic, the matching source, the PSX SDK
replacement or the SDL renderer. Classic must not link the Enhanced engine to obtain it. Reuse the
current machine VBlank boundary, disc providers, revision metadata, feature configuration and UI
event routing where appropriate. Keep account tokens outside memory cards, save states and replay
logs.

Minimum adapter responsibilities:

- Identify the user's original verified disc via the official RA hash algorithm (not the port
  executable, a hardcoded game ID, or a modified asset bundle). Preserve the hash at extraction
  where appropriate; do not infer it from serial alone.
- Expose bounded, read-only original-console address reads. Translate using the correct revision,
  guest memory, resident data and active overlay state. Native pointers, structure padding and
  widened fields are not original PS1 bytes. Use generated address/field metadata where possible and
  explicit adapters for fields that cannot be mapped generically. Unsupported reads return failure
  rather than invented values. Never expose arbitrary host addresses or credentials.
- Evaluate the server-provided set on the simulation thread at a consistent post-VBlank boundary,
  not a host presentation frame. Serialize callbacks and avoid blocking simulation on network
  operations. Suspend live evaluation in tests, replay and speculative execution.
- Reuse the official client for login, session management, unlocks and rich presence. Persist only
  username and token in an appropriate platform store; never persist passwords or log credentials.
  Supply a stable, project-specific versioned User-Agent on every request and register it with RA
  administration.
- Follow the upstream client lifecycle for reset, pause, unload and progress serialization.
  Coordinate restore/rewind with achievement progress; do not evaluate a partly restored machine or
  submit unlocks from deterministic tests.
- Reject unsupported content revisions or gameplay modifications when their memory semantics cannot
  be verified. Do not silently use a retail set for incompatible Reborn mechanics. All ports remain
  casual-only.

## Delivery gates

1. Pin rcheevos and provide an optional, host-side build target with mock HTTPS transport, in-memory
   credential store and no live accounts in CI.
1. Validate original disc hashing against upstream rcheevos and test bounds, endian conversion,
   overlay transitions and native structure translations against independent emulator captures of
   the same original game revision.
1. Attach the adapter to Classic and Enhanced post-VBlank paths; demonstrate identical reads and
   achievement evaluation on shared routes. Verify disabled builds link no RA/network service and
   retain parity.
1. Implement login/token handling and minimal notification/list UI, with an explicitly opted-in
   casual-mode live test. Register the User-Agent.
1. For each additional revision/platform, require a successful build, mapped memory coverage and
   lifecycle tests before advertising support.
1. For Reborn, introduce the same read-only projection on semantic gameplay state and validate
   against the existing set. Leave achievements unavailable where changed semantics make the set
   incompatible; coordinate with RA staff before any alternate set or future policy change.

## References

- [RetroAchievements: Recomps & Decomps](https://docs.retroachievements.org/general/recomps-and-decomps)
- [rcheevos](https://github.com/RetroAchievements/rcheevos)
- [rc_client integration](https://github.com/RetroAchievements/rcheevos/wiki/rc_client-integration)
- [Hardcore compliance](https://docs.retroachievements.org/general/hardcore-compliance)
