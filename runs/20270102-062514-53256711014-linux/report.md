# HydrogenVM report — f9ac4c6

2027-01-02T06:09:51+00:00 · AMD EPYC 9V74 80-Core Processor (x86_64, Linux 7.0.0-1020-azure)

**All tests passed.**

| Suite | Passed | Failed | Skipped | Time |
|---|---:|---:|---:|---:|
| build | 1 | 0 | 0 | 479.9s |
| tools | 1 | 0 | 0 | 6.5s |
| cpu | 15 | 0 | 0 | 0.6s |
| ios | 6 | 0 | 0 | 2.2s |
| bench | 5 | 0 | 0 | 18.6s |

## Speed

CoreMark **2279.8** iterations/s (762.5 guest MIPS)

| Original device | CPU | Device CoreMark (est.) | Emulator | Effective clock |
|---|---|---:|---:|---:|
| iPhone 3GS | Cortex-A8 | 1440 | **158.3%** | 950 MHz |
| iPhone 4 | Apple A4 (Cortex-A8) | 1920 | **118.7%** | 950 MHz |
| iPhone 4S | Apple A5 (Cortex-A9) | 2400 | **95.0%** | 760 MHz |
| iPhone 5 ← goal | Apple A6 (Swift) | 4550 | **50.1%** | 651 MHz |

Raw interpreter speed (CPU test programs): ctests_thumb 557 MIPS, ctests_arm 600 MIPS, ftests_vfp_thumb_softfp 586 MIPS, ftests_neon_thumb 488 MIPS

| App | Wall | Frames | Avg frame | Max frame | Slow frames |
|---|---:|---:|---:|---:|---:|
| CTest | 0.06s | 0 | 0.00 ms | 0.00 ms | 0 |
| CTestLegacy | 0.06s | 0 | 0.00 ms | 0.00 ms | 0 |
| BinPlist | 0.06s | 0 | 0.00 ms | 0.00 ms | 0 |
| ObjCTest | 0.06s | 0 | 0.00 ms | 0.00 ms | 0 |
| FoundationTest | 0.67s | 0 | 0.00 ms | 0.00 ms | 0 |
| UIKitTest | 1.04s | 61 | 0.31 ms | 5.64 ms | 0 |

## Problems (52)

### Below speed goal (1)

- **bench / coremark**: 50.1% of iPhone 5 single-core speed (goal: 100%)

### Warnings (51)

- **build / compiler**: src/loader/MachO.cpp:213:31: warning: 'atomic_load<Hydrogen::Loader::MethodSymbols>' is deprecated: use 'std::atomic<std::shared_ptr<T>>' instead [-Wdeprecated-declarations]
- **build / compiler**: src/runtime/android/JavaServices.cpp:311:10: warning: missing field 'lengths' initializer [-Wmissing-field-initializers]
- **build / compiler**: src/runtime/android/JavaStdlib.cpp:55:9: warning: unused function 'readByteFromInputStream' [-Wunused-function]
- **build / compiler**: src/runtime/android/OpenSLES.cpp:36:85: warning: unused variable 'kLocatorOutputMix' [-Wunused-const-variable]
- **build / compiler**: src/runtime/android/dex/CoreLang.cpp:56:16: warning: unused function 'utf8ToU16' [-Wunused-function]
- **build / compiler**: src/runtime/android/dex/CoreLang.cpp:81:13: warning: unused function 'u16ToUtf8' [-Wunused-function]
- **build / compiler**: src/runtime/android/dex/JniBridge.cpp:1043:14: warning: missing field 'lengths' initializer [-Wmissing-field-initializers]
- **build / compiler**: src/runtime/android/dex/JniBridge.cpp:324:31: warning: comparison of integers of different signs: 'int32_t' (aka 'int') and 'uint32_t' (aka 'unsigned int') [-Wsign-compare]
- **build / compiler**: src/runtime/android/dex/System.cpp:372:89: warning: add explicit braces to avoid dangling else [-Wdangling-else]
- **build / compiler**: src/runtime/foundation/Collections.cpp:1321:10: warning: missing field 'lengths' initializer [-Wmissing-field-initializers]
- **build / compiler**: src/runtime/foundation/CompatibilityClasses.cpp:240:42: warning: missing field 'retained' initializer [-Wmissing-field-initializers]
- **build / compiler**: src/runtime/foundation/NSNumber.cpp:153:9: warning: variable 'depth' set but not used [-Wunused-but-set-variable]
- **build / compiler**: src/runtime/foundation/RunLoop.cpp:656:13: warning: unused variable 'cx' [-Wunused-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:251:6: warning: unused function 'have' [-Wunused-function]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:38:37: warning: unused variable 'kUnsignedByte' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:38:61: warning: unused variable 'kByte' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:38:77: warning: unused variable 'kShort' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:51:73: warning: unused variable 'kTextureBinding2D' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:68:20: warning: unused variable 'kActiveTexture' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:77:73: warning: unused variable 'kElementArrayBufferBinding' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:79:108: warning: unused variable 'kCullFace' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:79:87: warning: unused variable 'kDepthTest' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:80:20: warning: unused variable 'kCurrentProgram' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:81:20: warning: unused variable 'kFramebuffer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/Gles1Emu.cpp:81:43: warning: unused variable 'kRenderbuffer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:42:44: warning: unused variable 'kPackAlignment' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:50:20: warning: unused variable 'kVertexArrayPointer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:50:50: warning: unused variable 'kNormalArrayPointer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:50:80: warning: unused variable 'kColorArrayPointer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:51:20: warning: unused variable 'kTexCoordArrayPointer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:51:52: warning: unused variable 'kPointSizeArrayPointer' [-Wunused-const-variable]
- **build / compiler**: src/runtime/gl/HostGL.cpp:618:16: warning: unused function 'hgGetIntFwd' [-Wunused-function]
- **build / compiler**: src/runtime/graphics/Text.cpp:69:133: warning: '&&' within '||' [-Wlogical-op-parentheses]
- **build / compiler**: src/runtime/libc/LibStdcxx.cpp:38:40: warning: unused variable 'kBinary' [-Wunused-const-variable]
- **build / compiler**: src/runtime/libc/LibStdcxxStreams.cpp:102:35: warning: unused variable 'kIosSize' [-Wunused-const-variable]
- **build / compiler**: src/runtime/libc/LibcxxStreams.cpp:729:9: warning: unused function 'wsbEof' [-Wunused-function]
- **build / compiler**: src/runtime/libc/LibcxxStreams.cpp:730:9: warning: unused function 'wsbEofChar' [-Wunused-function]
- **build / compiler**: src/runtime/libc/Net.cpp:583:10: warning: unused function 'n_nullHost' [-Wunused-function]
- **build / compiler**: src/runtime/libc/Posix.cpp:66:64: warning: unused variable 'KERN_ABORTED' [-Wunused-const-variable]
- **build / compiler**: src/runtime/objc/Runtime.cpp:102:10: warning: 'atomic_store<Hydrogen::Loader::MethodSymbols>' is deprecated: use 'std::atomic<std::shared_ptr<T>>' instead [-Wdeprecated-declarations]
- **build / compiler**: src/runtime/objc/Runtime.cpp:11:46: warning: unused variable 'RO_HAS_CXX_STRUCTORS' [-Wunused-const-variable]
- **build / compiler**: src/runtime/objc/Runtime.cpp:984:10: warning: 'atomic_store<Hydrogen::Loader::MethodSymbols>' is deprecated: use 'std::atomic<std::shared_ptr<T>>' instead [-Wdeprecated-declarations]
- **build / compiler**: src/runtime/uikit/CoreGraphics.cpp:32:17: warning: unused variable 'kPi' [-Wunused-const-variable]
- **build / compiler**: src/runtime/uikit/CoreGraphics.cpp:40:6: warning: unused function 'obj_dealloc' [-Wunused-function]
- **build / compiler**: src/runtime/uikit/PlatformStubs.cpp:2139:9: warning: unused function 'aug_ok3' [-Wunused-function]
- **build / compiler**: src/runtime/uikit/PlatformStubs.cpp:2388:6: warning: unused function 'avs_yesErr' [-Wunused-function]
- **build / compiler**: src/runtime/uikit/PlatformStubs.cpp:2410:10: warning: unused function 'avs_zero' [-Wunused-function]
- **build / compiler**: src/runtime/uikit/UIControls.cpp:14:60: warning: unused variable 'kP' [-Wunused-const-variable]
- **build / compiler**: src/runtime/uikit/UIControls.cpp:17:4: warning: unused function 'allocInit' [-Wunused-function]
- **build / compiler**: src/runtime/uikit/UIView.cpp:14:17: warning: unused variable 'kPi' [-Wunused-const-variable]
- **build / compiler**: tests/runner/TestRunner.cpp:14208:29: warning: 'atomic_load<Hydrogen::Loader::MethodSymbols>' is deprecated: use 'std::atomic<std::shared_ptr<T>>' instead [-Wdeprecated-declarations]

