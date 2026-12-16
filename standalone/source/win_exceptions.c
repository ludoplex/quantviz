/* Lets Windows DLLs raise and catch their own exceptions inside an APE.
 *
 * Windows code uses exceptions internally: RPC errors, C++ throw, OutputDebugString. Vectored
 * handlers run before the __except block that is waiting for them, and Cosmopolitan (5.0.0, and
 * master on 2026-12-11) registers two that end the process for every exception code. One real case:
 * NVIDIA's OpenGL driver asks winspool.drv about printers while it creates a context, which raises
 * RPC error 1753 when the Print Spooler service is disabled.
 *
 * Cosmopolitan registers one handler through the import pointer of AddVectoredExceptionHandler and
 * the other through the function of that name. The program is linked with --wrap for both symbols,
 * so the versions here are used instead and put a filter in front of each handler. Real crashes
 * still reach Cosmopolitan.
 *
 * That alone is not enough: Windows only runs __except blocks that lie inside the stack range it
 * has on record for the thread, and Cosmopolitan runs main() on a stack of its own without updating
 * the record. win_exceptions_init() updates it, as Windows does when it switches fibers. */
#include "win_exceptions.h"

#include <cosmo.h>

#ifdef __x86_64__
#  include <libc/nt/dll.h>
#  include <libc/nt/memory.h>
#  include <libc/nt/struct/memorybasicinformation.h>
#  include <libc/nt/struct/ntexceptionpointers.h>
#  include <libc/nt/thunk/msabi.h>
#  include <signal.h>

#  define CONTINUE_SEARCH 0
#  define MAX_HANDLERS 4

typedef __msabi unsigned (*veh)(struct NtExceptionPointers *);
typedef __msabi int64_t (*add_veh)(uint32_t first, veh handler);

extern const add_veh __real___imp_AddVectoredExceptionHandler;
int __sig_crash_sig(unsigned exception, int *code); /* Cosmopolitan's table of crash codes */

static veh handlers[MAX_HANDLERS];
static int n_handlers;

/* The first registration happens before Cosmopolitan's runtime is up and these also run on threads
 * that Windows made, so nothing here may use thread-local storage or the C library. */
__attribute__((no_instrument_function)) static unsigned filter(struct NtExceptionPointers *ep,
                                                               int slot) {
  unsigned exception = ep->ExceptionRecord->ExceptionCode;
  int code;
  __sig_crash_sig(exception, &code);
  /* for an exception that is not in its table, the code it reports is the exception itself */
  if ((unsigned)code == exception) return CONTINUE_SEARCH;
  return handlers[slot](ep);
}

#  define STUB(i)                                                            \
    __attribute__((no_instrument_function)) static __msabi unsigned stub##i( \
        struct NtExceptionPointers *ep) {                                    \
      return filter(ep, i);                                                  \
    }
STUB(0)
STUB(1)
STUB(2)
STUB(3)
static const veh stubs[MAX_HANDLERS] = {stub0, stub1, stub2, stub3};

__attribute__((no_instrument_function)) static __msabi int64_t add_filtered(uint32_t first,
                                                                            veh handler) {
  if (n_handlers == MAX_HANDLERS) return __real___imp_AddVectoredExceptionHandler(first, handler);
  handlers[n_handlers] = handler;
  return __real___imp_AddVectoredExceptionHandler(first, stubs[n_handlers++]);
}

const add_veh __wrap___imp_AddVectoredExceptionHandler = add_filtered;

int64_t __wrap_AddVectoredExceptionHandler(uint32_t first, veh handler) {
  return add_filtered(first, handler);
}

void win_exceptions_init(void) {
  if (!IsWindows()) return;
  struct NtMemoryBasicInformation mi;
  char *here = __builtin_frame_address(0), *limit, *base;
  if (!VirtualQuery(here, &mi, sizeof mi)) return;
  /* a query describes the pages from the given one upwards, so start at the bottom (guard pages)
   * and stop at the region that holds this frame */
  base = mi.AllocationBase;
  do {
    limit = base;
    if (!VirtualQuery(limit, &mi, sizeof mi)) return;
    base = limit + mi.RegionSize;
  } while (base <= here);
  /* NT_TIB: StackBase is at gs:8, StackLimit at gs:16 */
  __asm__ volatile("mov %0,%%gs:8\n\tmov %1,%%gs:16" : : "r"(base), "r"(limit) : "memory");
}

typedef __msabi void (*output_debug_string)(const char *);

static volatile sig_atomic_t caught;

static void on_signal(int sig) {
  (void)sig;
  caught = 1;
}

int win_exceptions_selftest(FILE *out) {
  if (!IsWindows()) return 0;
  output_debug_string ods
      = (output_debug_string)GetProcAddress(GetModuleHandle("kernel32.dll"), "OutputDebugStringA");
  if (!ods) return 1;
  struct sigaction sa = {.sa_handler = on_signal}, old;
  sigaction(SIGSEGV, &sa, &old);
  ods("quantviz selftest\n"); /* raises an exception and catches it */
  sigaction(SIGSEGV, &old, NULL);
  fprintf(out, "windows exceptions left to windows: %s\n", caught ? "FAIL" : "ok");
  return caught;
}
#else /* only the x86-64 half of the APE runs on Windows */
void win_exceptions_init(void) {}

int win_exceptions_selftest(FILE *out) {
  (void)out;
  return 0;
}
#endif
