# Guest C++ Runtime `libSystem.B.dylib` Import Audit (S4)

**Initiative:** Guest-Dylib Initiative — Wave 1 (`S4`)  
**Tool:** `tools/guestlibs/import_audit.py`  
**Refs:** `#311`, `#330`  
**Import source:** the reference import manifest (`DEFAULT_LIBRARY_IMPORTS`), not inspected dylibs. To audit your own builds run `python3 tools/guestlibs/import_audit.py --dylib-dir <dir> --out /tmp/guestlib_imports.md` (do not overwrite this checked-in report).

## 1. Executive Summary

Before enabling guest C++ runtime dynamic libraries (`libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib`) behind the per-app `guestLibs` switch, every external C/POSIX/Mach symbol those libraries import from `/usr/lib/libSystem.B.dylib` must be cross-checked against HydrogenVM's host-side `src/runtime/libc/` registrations.

Across all four ARMv7 C++ runtime libraries, there are **169 unique `libSystem.B.dylib` imports**:
- **`present`**: **166** symbols (implemented in `src/runtime/libc/` with real or honest-approx behaviour)
- **`stubbed-dishonestly`**: **1** symbols (registered in `src/runtime/libc/`, but returning a fixed `"C"` locale pointer or no-op success without full state)
- **`unverified`**: **0** symbols (registered, but no body was resolved; not counted as implemented)
- **`missing`**: **2** symbols (not registered in HydrogenVM's symbol table; tracked in `#330`)

Unresolved HLE bodies remain unverified even if support metadata says Real. This source audit is not a runtime API-conformance result.

### Per-Library Summary

| Guest Dylib | Target Family | Total `libSystem` Imports | `present` | `stubbed-dishonestly` | `unverified` | `missing` |
|---|---|---:|---:|---:|---:|---:|
| `libgcc_s.1.dylib` | Target 1 (iOS 3–5 GCC unwinder) | 14 | 14 | 0 | 0 | 0 |
| `libstdc++.6.dylib` | Target 1 (iOS 3–5 GNU libstdc++) | 77 | 76 | 1 | 0 | 0 |
| `libc++abi.dylib` | Target 2 (iOS 5+ LLVM libc++abi) | 35 | 33 | 0 | 0 | 2 |
| `libc++.1.dylib` | Target 2 (iOS 5+ LLVM libc++) | 159 | 158 | 1 | 0 | 0 |

---

## 2. Key Findings & Actionable Gaps

### 2.1 `libgcc_s.1.dylib` Coverage (`14 / 14 present`, `0 stubbed-dishonestly`, `0 missing`)

Every `libSystem.B.dylib` import required by `libgcc_s.1.dylib` is classified in the symbol table below.
- **Stubbed dishonestly**: none.
- **Unverified**: none.

### 2.2 `libc++abi.dylib` Coverage (`33 / 35 present`, `0 stubbed-dishonestly`, `2 missing`)

- **Missing (2)**: `_aligned_alloc`, `_dyld_register_func_for_add_image`.
- **Stubbed dishonestly**: none.
- **Unverified**: none.

### 2.3 `libstdc++.6.dylib` Coverage (`76 / 77 present`, `1 stubbed-dishonestly`, `0 missing`)

- **Unverified**: none.
- **Missing (0)**: none.
- **Stubbed dishonestly (1)**: `_setlocale`.

### 2.4 `libc++.1.dylib` Missing Symbol Clusters (`158 / 159 present`, `1 stubbed-dishonestly`, `0 missing`)

- **Unverified**: none.
- **Stubbed dishonestly (1)**: `_setlocale`.
- **Extended Locale (`<xlocale.h>`) Lifecycle & `*_l` Functions (0 symbols)**:
  - Locale lifecycle (0): none.
  - Character classification, case mapping & `localeconv_l` (0): none.
  - Numeric/string formatting & collation with explicit `locale_t` (0): none.
- **Multibyte / Wide-Character Conversion & Collation (`<wchar.h>` / `<string.h>`) Functions (0 symbols)**: none.
- **Long-Double String Parsers (0 symbols)**: none.
- **POSIX Message Catalogs (0 symbols)**: none.
- **Other Unclassified Symbols (0 symbols)**: none.

---

## 3. Complete Symbol-by-Symbol Audit Table

| Symbol | Imported By | Status | HydrogenVM Source | Notes |
|---|---|---|---|---|
| `___cxa_atexit` | `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:644` | Handler `p_cxa_atexit` |
| `___error` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1410` | Handler `s_error` |
| `___mb_cur_max` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:595` | Guest data symbol |
| `___stderrp` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:648` | Guest global data cell |
| `___stdinp` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:648` | Guest global data cell |
| `___stdoutp` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:648` | Guest global data cell |
| `_abort` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:642` | Handler `p_abort` |
| `_aligned_alloc` | `libc++abi.dylib` | `missing` | `—` | Not registered in HydrogenVM symbol tables |
| `_asprintf` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:665` | Handler `f_asprintf` |
| `_btowc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:690` | Handler `w_btowc` |
| `_calloc` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:540` | Handler `m_calloc` |
| `_catclose` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:653` | `SupportStatus::Real` — no catalogue is ever open: EBADF |
| `_catgets` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:652` | `SupportStatus::Real` — the caller's own text |
| `_catopen` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:652` | `SupportStatus::Real` — no message catalogue is installed: ENOENT |
| `_clock_gettime` | `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:168` | Handler `t_clock_gettime` |
| `_close` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1473` | Handler `f_close` |
| `_dladdr` | `libgcc_s.1.dylib`, `libc++abi.dylib` | `present` | `src/runtime/libc/System.cpp:1467` | Handler `d_dladdr` |
| `_duplocale` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:668` | `SupportStatus::Approx` — one locale (C/en_US); distinct handles |
| `_dyld_register_func_for_add_image` | `libc++abi.dylib` | `missing` | `src/runtime/libc/System.cpp:1458` | Registered only under `__dyld_register_func_for_add_image` (2 leading underscores); single-underscore alias `_dyld_register_func_for_add_image` is missing (S5 scope) |
| `_fflush` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:696` | Handler `f_fflush` |
| `_fgetc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:682` | Handler `f_fgetc` |
| `_fprintf` | `libc++abi.dylib` | `present` | `src/runtime/libc/Stdio.cpp:655` | Handler `f_fprintf` |
| `_fputc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:670` | Handler `f_fputc` |
| `_fputs` | `libc++abi.dylib` | `present` | `src/runtime/libc/Stdio.cpp:669` | Handler `f_fputs` |
| `_fread` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:681` | Handler `f_fread` |
| `_free` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:543` | Handler `m_free` |
| `_freelocale` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:669` | `SupportStatus::Real` — frees the handle |
| `_fseek` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:688` | Handler `f_fseek` |
| `_fseeko` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:689` | Handler `f_fseeko` |
| `_ftell` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:690` | Handler `f_ftell` |
| `_ftello` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:691` | Handler `f_ftello` |
| `_fwrite` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:673` | Handler `f_fwrite` |
| `_getc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:683` | Handler `f_fgetc` |
| `_gettimeofday` | `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:161` | Handler `t_gettimeofday` |
| `_isalnum_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_isalpha_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_isblank_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iscntrl_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_isdigit_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_isgraph_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_islower_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_isprint_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_ispunct_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_isspace_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_isupper_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswalpha_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iswblank_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iswcntrl_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iswdigit_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iswgraph_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:655` | `SupportStatus::Real` — one locale |
| `_iswlower_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswprint_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswpunct_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswspace_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswupper_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_iswxdigit_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_isxdigit_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:656` | `SupportStatus::Real` — one locale |
| `_localeconv` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Posix.cpp:335` | Handler `p_localeconv` |
| `_localeconv_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:649` | `SupportStatus::Real` — one locale |
| `_lseek` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1478` | Handler `f_lseek` |
| `_mach_absolute_time` | `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:163` | Handler `t_mach_absolute_time` |
| `_mach_timebase_info` | `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:164` | Handler `t_mach_timebase_info` |
| `_malloc` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:539` | Handler `m_malloc` |
| `_mbrlen` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:693` | Handler `w_mbrlen` |
| `_mbrtowc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:692` | Handler `w_mbrtowc` |
| `_mbsnrtowcs` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:651` | `SupportStatus::Approx` — one byte per character |
| `_mbsrtowcs` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:633` | `SupportStatus::Approx` — one byte per character |
| `_mbtowc` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:694` | Handler `w_mbtowc` |
| `_memchr` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:608` | Handler `s_memchr` |
| `_memcmp` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:606` | Handler `s_memcmp` |
| `_memcpy` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:600` | Handler `s_memcpy` |
| `_memmove` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:601` | Handler `s_memcpy` |
| `_memset` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:604` | Handler `s_memset` |
| `_nanosleep` | `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:167` | Handler `t_nanosleep` |
| `_newlocale` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:667` | `SupportStatus::Approx` — one locale (C/en_US); distinct handles |
| `_open` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1470` | Handler `f_open` |
| `_poll` | `libstdc++.6.dylib` | `present` | `src/runtime/libc/Net.cpp:1091` | Handler `n_poll` |
| `_posix_memalign` | `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:545` | Handler `m_posix_memalign` |
| `_pthread_cond_broadcast` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:687` | `SupportStatus::Approx` — Wakes all current waiters and always reports success; waits poll for cancellation and stop |
| `_pthread_cond_destroy` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:689` | Handler `pc_destroy` |
| `_pthread_cond_init` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:681` | Handler `pc_init` |
| `_pthread_cond_signal` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:685` | `SupportStatus::Approx` — Wakes one current waiter and always reports success; waits poll for cancellation and stop |
| `_pthread_cond_timedwait` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:683` | Handler `pc_timedwait` |
| `_pthread_cond_wait` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:682` | Handler `pc_wait` |
| `_pthread_detach` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:721` | Handler `t_detach` |
| `_pthread_equal` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:723` | Handler `t_equal` |
| `_pthread_getspecific` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:702` | Handler `k_get` |
| `_pthread_join` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:720` | Handler `t_join` |
| `_pthread_key_create` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:700` | Handler `k_create` |
| `_pthread_key_delete` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:701` | Handler `k_delete` |
| `_pthread_mutex_destroy` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:674` | Handler `pm_destroy` |
| `_pthread_mutex_init` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:670` | `SupportStatus::Real` — host-backed guest mutex: normal, recursive or error-check from the attribute |
| `_pthread_mutex_lock` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:671` | Handler `pm_lock` |
| `_pthread_mutex_trylock` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:672` | Handler `pm_trylock` |
| `_pthread_mutex_unlock` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:673` | Handler `pm_unlock` |
| `_pthread_mutexattr_destroy` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:678` | POSIX mutex attributes are guest-memory POD; destruction requires no resource release (matched initializer/destructor bodies) |
| `_pthread_mutexattr_init` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:675` | Handler `pma_init` |
| `_pthread_mutexattr_settype` | `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:676` | Handler `pma_settype` |
| `_pthread_once` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:699` | `SupportStatus::Real` — runs the routine once; other callers wait for it |
| `_pthread_self` | `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:722` | Handler `t_self` |
| `_pthread_setspecific` | `libgcc_s.1.dylib`, `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:703` | Handler `k_set` |
| `_putc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:671` | Handler `f_fputc` |
| `_read` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1474` | Handler `f_read` |
| `_realloc` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:541` | Handler `m_realloc` |
| `_sched_yield` | `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Pthread.cpp:732` | Handler `sched_yield_` |
| `_setlocale` | `libstdc++.6.dylib`, `libc++.1.dylib` | `stubbed-dishonestly` | `src/runtime/libc/Posix.cpp:334` | Handler `p_setlocale` returns fixed `"C"` string regardless of requested category/locale |
| `_snprintf` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:659` | Handler `f_snprintf` |
| `_snprintf_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:719` | Handler `f_snprintf_l` |
| `_sprintf` | `libstdc++.6.dylib` | `present` | `src/runtime/libc/Stdio.cpp:657` | Handler `f_sprintf` |
| `_sscanf` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:703` | Handler `f_sscanf` |
| `_sscanf_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:723` | Handler `f_sscanf_l` |
| `_stat` | `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1488` | Handler `f_stat` |
| `_strchr` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:634` | Handler `s_strchr` |
| `_strcmp` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:616` | Handler `s_strcmp` |
| `_strcoll` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:620` | Handler `s_strcoll` |
| `_strcoll_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:648` | `SupportStatus::Real` — one locale |
| `_strcpy` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:621` | Handler `s_strcpy` |
| `_strerror` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:649` | Handler `s_strerror` |
| `_strerror_r` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:650` | Handler `s_strerror_r` |
| `_strftime` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Time.cpp:176` | Handler `t_strftime` |
| `_strftime_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:648` | `SupportStatus::Real` — one locale |
| `_strlen` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:614` | Handler `s_strlen` |
| `_strncmp` | `libstdc++.6.dylib`, `libc++abi.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:617` | Handler `s_strncmp` |
| `_strtod` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:580` | Handler `c_strtod` |
| `_strtod_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:647` | `SupportStatus::Real` — one locale |
| `_strtof` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:583` | Handler `c_strtof` |
| `_strtof_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:647` | `SupportStatus::Real` — one locale |
| `_strtol` | `libstdc++.6.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:574` | Handler `c_strtol` |
| `_strtold` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:631` | Guest data symbol |
| `_strtold_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:647` | `SupportStatus::Real` — one locale; long double is double |
| `_strtoll` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:576` | Handler `c_strtoll` |
| `_strtoll_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:646` | `SupportStatus::Real` — one locale |
| `_strtoul` | `libstdc++.6.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:575` | Handler `c_strtoul` |
| `_strtoull` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:578` | Handler `c_strtoull` |
| `_strtoull_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:646` | `SupportStatus::Real` — one locale |
| `_strxfrm` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:698` | Handler `s_strxfrm` |
| `_strxfrm_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:648` | `SupportStatus::Real` — one locale |
| `_sysconf` | `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1445` | Handler `s_sysconf` |
| `_tolower_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:673` | Handler `c_tolower_l` |
| `_toupper_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:672` | Handler `c_toupper_l` |
| `_towlower_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:649` | `SupportStatus::Real` — one locale |
| `_towupper_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:649` | `SupportStatus::Real` — one locale |
| `_ungetc` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:686` | Handler `f_ungetc` |
| `_uselocale` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:670` | `SupportStatus::Real` — per-thread current locale, LC_GLOBAL_LOCALE first |
| `_vasprintf` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:666` | Handler `f_vasprintf` |
| `_vfprintf` | `libc++abi.dylib` | `present` | `src/runtime/libc/Stdio.cpp:656` | Handler `f_vfprintf` |
| `_vsnprintf` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:663` | Handler `f_vsnprintf` |
| `_vsscanf` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdio.cpp:704` | Handler `f_vsscanf` |
| `_wcrtomb` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:695` | Handler `w_wcrtomb` |
| `_wcscmp` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:680` | Handler `w_wcscmp` |
| `_wcscoll` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:699` | Handler `w_wcscoll` |
| `_wcscoll_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:650` | `SupportStatus::Real` — one locale |
| `_wcslen` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:675` | Handler `w_wcslen` |
| `_wcsnrtombs` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:651` | `SupportStatus::Approx` — one byte per character |
| `_wcsrtombs` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:633` | `SupportStatus::Approx` — one byte per character |
| `_wcstod` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:588` | Handler `c_wcstod` |
| `_wcstof` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:589` | Handler `c_wcstof` |
| `_wcstold` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:631` | Guest data symbol |
| `_wcstoll` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:586` | Handler `c_wcstoll` |
| `_wcstoull` | `libc++.1.dylib` | `present` | `src/runtime/libc/Stdlib.cpp:587` | Handler `c_wcstoull` |
| `_wcsxfrm` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:700` | Handler `w_wcsxfrm` |
| `_wcsxfrm_l` | `libc++.1.dylib` | `present` | `src/runtime/libc/LibcExtra.cpp:650` | `SupportStatus::Real` — one locale |
| `_wctob` | `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:691` | Handler `w_wctob` |
| `_wmemchr` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:689` | Handler `w_wmemchr` |
| `_wmemcmp` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:688` | Handler `w_wmemcmp` |
| `_wmemcpy` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:685` | Handler `w_wmemcpy` |
| `_wmemmove` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:686` | Handler `w_wmemcpy` |
| `_wmemset` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/String.cpp:687` | Handler `w_wmemset` |
| `_write` | `libstdc++.6.dylib`, `libc++.1.dylib` | `present` | `src/runtime/libc/System.cpp:1475` | Handler `f_write` |
