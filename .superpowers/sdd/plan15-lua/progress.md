Ruling: audio backend = XAudio2 (Windows SDK) + PCM16 WAV; no-device logs once and no-ops — UAudioSubsystem had no playback backend, spec 17 needs Audio.Play — cost: extra platform code, XAudio2 2.9 requires Win10.
L3 review approve-with-fixes; queued L3-fix. Ruling I4: script Camera.* call disables spectator movement for the session. Ruling I5: World.Spawn accepts basic shape/light names via AddActor path.
Closure: L4/L5, review fixes and final Lua stability follow-up landed through e030f3b; Spinner and log follow-ups are 2805b0d and 16a40d5. Interactive acceptance remains open.
