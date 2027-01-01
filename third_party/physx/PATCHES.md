# PhysX, as it is here

NVIDIA PhysX SDK 5.9.1 (tag `110.3-omni-and-physx-5.9.1`, https://github.com/NVIDIA-Omniverse/PhysX), Apache License 2.0 (`LICENSE.md`). Anything that ships it has to ship that licence too.

**Left out:** everything for the GPU, vehicles, the visual debugger's runtime, build scripts, samples, docs. `include/` is whole.

**Changed** (each is marked `eng:` where there's room for a comment):

- `include/foundation/PxVecMathSSE.h`, `include/foundation/windows/PxWindowsInlineAoS.h`: `rcpps`, `rcpss` and `rsqrtps` are replaced by real divisions and square roots. Intel and AMD round those three differently, and everyone in a game has to get the same answer.
- `include/foundation/PxPreprocessor.h`: the packing check knows `long` is 4 bytes on Windows with clang too.
- `PxPreprocessor.h` again, and the Windows vector maths headers: alignment by `__declspec(align)` is MSVC only. MinGW turns it into an attribute it then ignores, and aligned loads crash.
- `source/foundation/windows/FdWindowsThread.cpp`: naming a thread for the debugger is MSVC only (MinGW has no `__try`).
- `source/foundation/windows/FdWindowsSocket.cpp`: `winsock2.h` in lower case, as MinGW has it.

**To update:** copy the same folders from the new version, make these changes again, list the files anew in `sources.zig`, and run `zig build physics-test` and `zig build physics-test -Dtarget=x86_64-windows-gnu -fwine`.
