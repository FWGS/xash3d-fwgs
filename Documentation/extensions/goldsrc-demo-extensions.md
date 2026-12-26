# GoldSrc demo extensions

Xash3D FWGS can and by default records demos in the GoldSrc container (`HLDEMO`, demo protocol 5).
Extra data is stored only where GoldSrc and HLTV never look or skip by length, so a demo recorded over the GoldSrc protocol still plays in the original client.

All values are little-endian.

## Extension block

Written right after the demo header, at offset `544`, in every demo the engine records. The first section follows it.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | signature | `FWGS` |
| 4 | 4 | version | `2` |
| 8 | 4 | size | size of the block, `84` |
| 12 | 4 | flags | `0`, reserved |
| 16 | 4 | host_fps | `float`, framerate the demo was recorded at |
| 20 | 64 | comment | map title when recording started, NUL-terminated |

A reader ignores the block if the signature or version doesn't match.
A demo that wasn't finalized has no directory, so its first section is found by skipping the block by its size, whatever the version is.

GoldSrc and HLTV find the directory through `directory_offset` and the sections through the offsets in it, so they never read the block.
Keep in mind that of the GoldSrc demo editing commands, `appenddemo`, `swapdemo` and `setdemoinfo` keep the block, while `removedemo` drops it.
Nothing stored in the extension block may be required for playback.

## Engine demo buffers

Data inside sections is stored as demo buffer frames (command `9`): the usual frame header, a 4-byte length, then the payload.
GoldSrc and HLTV skip the frame by its length.
A new command byte isn't an option: every reader handles an unknown command as a network message and desyncs.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 4 | signature | `FWGS` |
| 4 | 4 | type | buffer type |
| 8 | | data | depends on the type |

GoldSrc reads at most 32768 bytes of a buffer and desyncs on a longer one, so payloads must stay within that.

The engine consumes buffers with the `FWGS` signature and passes the rest to `Demo_ReadBuffer` in client.dll.
The signature is where client.dll expects its own buffer type.
GoldSrc passes these buffers to client.dll, and the SDK clients skip unknown types: they print `Unknown demo buffer type, skipping.` when `developer` is enabled.

### Type 1: usercmd

Written for every command the client creates while recording, so demos can be played with client-side prediction.

| Offset | Size | Field | Value |
|---|---|---|---|
| 8 | 4 | outgoing_sequence | `cls.netchan.outgoing_sequence` when the command was created |
| 12 | 4 | cmdnumber | `outgoing_sequence & CL_UPDATE_MASK` |
| 16 | | cmd | `usercmd_t` delta-encoded against a zeroed one with `MSG_WriteDeltaUsercmd`, using the `usercmd_t` delta description from the startup section |

Playback enables prediction for a section once it reads a usercmd in it. Sections added by `appenddemo` in GoldSrc have no usercmds and play without prediction.

The client predicts a usercmd from the last network message it read, so playback reads a usercmd together with the network message before it.
Prediction then plays the local weapon events, weapon animations and movement sounds again, and playback skips the recorded ones (commands `6`, `7` and `8`) for what it predicts.
Movement is predicted only if the recording client predicted it, with `cl_nopred` set to `0` in its userinfo: otherwise the server sent the movement sounds in the network messages.
