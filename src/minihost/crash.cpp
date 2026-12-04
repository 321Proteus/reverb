#include "crash.hpp"
#include "host.hpp"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <cstdlib>
#include <dlfcn.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/ucontext.h>
#else
#include <execinfo.h>
#include <link.h>
#include <ucontext.h>
#endif
#endif

namespace rv::host {

namespace {

char g_plugin_path[1024]; ///< The plugin's module, to mark its frames
std::atomic<bool> g_crashing{ false };

constexpr int MAX_FRAMES = 48;
constexpr uintptr_t NEAR_SYMBOL = 0x1000;

const char* base_name(const char* path) {
	const char* name = path;
	for (const char* p = path; *p; p++)
		if (*p == '/' || *p == '\\') name = p + 1;
	return name;
}

bool same_file(const char* a, const char* b) {
#ifdef _WIN32
	return _stricmp(a, b) == 0;
#else
	return std::strcmp(a, b) == 0;
#endif
}

/// What an address is in
struct AddrLocation {
	const char* path = nullptr; ///< The module's file, null if none
	uintptr_t base = 0;			///< Where the module is loaded
	uintptr_t ida = 0;			///< The address at the module's default base
	bool ida_known = false;
	const char* symbol = nullptr; ///< The nearest symbol before it, if near
	uintptr_t symbol_at = 0;
};

bool where_is(uintptr_t pc, AddrLocation* w);

uintptr_t g_self_base = 0; ///< Where the minihost is loaded

/// Mangled names get long: the start is enough
constexpr int MAX_SYMBOL = 60;

/**
 * @brief Logs a stack frame by frame. Of a run of the minihost's own frames
 * only the first is shown: the call into the plugin.
 */
struct Stack {
	int n = 0; ///< Frames seen
	int hidden = 0;
	bool last_self = false;

	bool full() const { return n >= MAX_FRAMES; }

	void add(uintptr_t pc) {
		char line[1024];
		AddrLocation w;
		const bool known = where_is(pc, &w);
		const bool self = known && w.base == g_self_base;
		if (self && last_self) {
			hidden++;
			n++;
			return;
		}
		end();
		last_self = self;
		const int i = n++;

		if (!known) {
			std::snprintf(line, sizeof(line), "  #%-2d 0x%llx (in no module)",
				i, (unsigned long long)pc);
			crash_log(line);
			return;
		}

		char sym[128] = "";
		if (w.symbol != nullptr && *w.symbol && pc - w.symbol_at < NEAR_SYMBOL)
			std::snprintf(sym, sizeof(sym), " (%.*s%s+0x%llx)", MAX_SYMBOL,
				w.symbol, std::strlen(w.symbol) > MAX_SYMBOL ? "..." : "",
				(unsigned long long)(pc - w.symbol_at));

		char ida[64] = "";
		if (w.ida_known)
			std::snprintf(
				ida, sizeof(ida), "  IDA 0x%llx", (unsigned long long)w.ida);

		const bool plugin = g_plugin_path[0] && same_file(base_name(w.path),
													base_name(g_plugin_path));
		std::snprintf(line, sizeof(line), "  #%-2d 0x%llx%s  %s+0x%llx%s%s", i,
			(unsigned long long)pc, sym, base_name(w.path),
			(unsigned long long)(pc - w.base), ida,
			plugin ? "  <- the plugin" : "");
		crash_log(line);
	}

	/// Logs how many frames were left out, if any
	void end() {
		if (hidden == 0) return;
		char line[64];
		std::snprintf(
			line, sizeof(line), "      (%d more in the minihost)", hidden);
		crash_log(line);
		hidden = 0;
	}
};

const char* thread_name() {
	return on_main_thread()	   ? "the main thread"
		   : on_audio_thread() ? "the audio thread"
							   : "another thread";
}

/// The last lines: the plugin's path, and how to use the addresses
void log_footer() {
	char line[1200];
	if (g_plugin_path[0]) {
		std::snprintf(line, sizeof(line), "  the plugin: %s", g_plugin_path);
		crash_log(line);
	}
	crash_log("  IDA: the address in the module's database at its default "
			  "base (Jump to address); after #0, return addresses");
}

#ifdef _WIN32

// Windows

/// The ImageBase in a PE file's header: the address IDA loads it at
bool preferred_base(HMODULE m, const char* path, uintptr_t* out) {
	struct Cached {
		HMODULE module;
		uintptr_t base;
		bool ok;
	};
	static Cached cache[32];
	static int cached = 0;
	for (int i = 0; i < cached; i++)
		if (cache[i].module == m) {
			*out = cache[i].base;
			return cache[i].ok;
		}

	// The loaded image's own header has the address it was loaded at
	static unsigned char head[4096];
	bool ok = false;
	uintptr_t base = 0;
	HANDLE f = CreateFileA(path, GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, 0, nullptr);
	DWORD got = 0;
	if (f != INVALID_HANDLE_VALUE) {
		if (ReadFile(f, head, sizeof(head), &got, nullptr) && got >= 64) {
			LONG nt = 0;
			std::memcpy(&nt, head + 0x3c, 4); // e_lfanew
			// "PE\0\0", the file header (20 bytes), then the optional header
			const DWORD opt = DWORD(nt) + 24;
			if (nt > 0 && opt + 32 <= got &&
				std::memcmp(head + nt, "PE", 3) == 0) {
				WORD magic = 0;
				std::memcpy(&magic, head + opt, 2);
				if (magic == 0x20b) { // PE32+
					uint64_t b = 0;
					std::memcpy(&b, head + opt + 24, 8);
					base = uintptr_t(b);
					ok = true;
				} else if (magic == 0x10b) {
					uint32_t b = 0;
					std::memcpy(&b, head + opt + 28, 4);
					base = b;
					ok = true;
				}
			}
		}
		CloseHandle(f);
	}

	if (cached < int(sizeof(cache) / sizeof(cache[0])))
		cache[cached++] = { m, base, ok };
	*out = base;
	return ok;
}

bool where_is(uintptr_t pc, AddrLocation* w) {
	HMODULE m = nullptr;
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
								GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			(LPCSTR)pc, &m))
		return false;

	static char path[MAX_PATH * 2];
	if (GetModuleFileNameA(m, path, sizeof(path)) == 0) return false;
	w->path = path;
	w->base = uintptr_t(m);
	uintptr_t pref = 0;
	w->ida_known = preferred_base(m, path, &pref);
	w->ida = pref + (pc - w->base);
	return true;
}

void describe(const EXCEPTION_RECORD* r, char* out, size_t size) {
	const DWORD code = r->ExceptionCode;
	switch (code) {
	case EXCEPTION_ACCESS_VIOLATION:
	case EXCEPTION_IN_PAGE_ERROR:	 {
		const ULONG_PTR kind =
			r->NumberParameters >= 2 ? r->ExceptionInformation[0] : 99;
		const char* how = kind == 0	  ? "reading"
						  : kind == 1 ? "writing to"
						  : kind == 8 ? "executing"
									  : "at";
		std::snprintf(out, size, "%s %s 0x%llx",
			code == EXCEPTION_ACCESS_VIOLATION ? "access violation"
											   : "page error",
			how,
			(unsigned long long)(r->NumberParameters >= 2
									 ? r->ExceptionInformation[1]
									 : 0));
		return;
	}
	case EXCEPTION_STACK_OVERFLOW:
		std::snprintf(out, size, "stack overflow");
		return;
	case EXCEPTION_ILLEGAL_INSTRUCTION:
		std::snprintf(out, size, "illegal instruction");
		return;
	case EXCEPTION_PRIV_INSTRUCTION:
		std::snprintf(out, size, "privileged instruction");
		return;
	case EXCEPTION_INT_DIVIDE_BY_ZERO:
		std::snprintf(out, size, "integer divide by zero");
		return;
	case EXCEPTION_BREAKPOINT: std::snprintf(out, size, "breakpoint"); return;
	case 0xE06D7363:
		std::snprintf(out, size, "C++ exception nobody caught");
		return;
	default: std::snprintf(out, size, "exception 0x%08lx", (unsigned long)code);
	}
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* ep) {
	if (g_crashing.exchange(true)) {
		Sleep(INFINITE); // another thread reports: the process ends with it
	}

	char what[160];
	describe(ep->ExceptionRecord, what, sizeof(what));
	char line[256];
	std::snprintf(
		line, sizeof(line), "crashed: %s, on %s", what, thread_name());
	crash_log(line);

	// Unwinding with the tables of x64 and ARM64 code (the .pdata)
	static CONTEXT c;
	c = *ep->ContextRecord;
#if defined(_M_X64) || defined(__x86_64__)
#define RV_PC c.Rip
#define RV_SP c.Rsp
#elif defined(_M_ARM64) || defined(__aarch64__)
#define RV_PC c.Pc
#define RV_SP c.Sp
#endif

#ifdef RV_PC
	Stack stack;
	while (!stack.full() && RV_PC != 0) {
		stack.add(uintptr_t(RV_PC));
		const DWORD64 pc = RV_PC, sp = RV_SP;

		DWORD64 image = 0;
		PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &image, nullptr);
		if (fn != nullptr) {
			PVOID data = nullptr;
			DWORD64 frame = 0;
			RtlVirtualUnwind(
				UNW_FLAG_NHANDLER, image, pc, fn, &c, &data, &frame, nullptr);
		} else {
#if defined(_M_X64) || defined(__x86_64__)
			// A leaf: the return address is on top of the stack
			if (c.Rsp == 0) break;
			c.Rip = *(DWORD64*)c.Rsp;
			c.Rsp += 8;
#else
			c.Pc = c.Lr;
#endif
		}
		if (RV_PC == pc && RV_SP == sp) break; // no progress
	}
#undef RV_PC
#undef RV_SP
#else
	Stack stack;
	stack.add(uintptr_t(ep->ExceptionRecord->ExceptionAddress));
#endif

	stack.end();
	log_footer();
	return EXCEPTION_CONTINUE_SEARCH; // the system ends the process
}

#else

// macOS and Linux

#ifdef __APPLE__

bool where_is(uintptr_t pc, AddrLocation* w) {
	Dl_info di;
	if (!dladdr((const void*)pc, &di) || di.dli_fbase == nullptr) return false;
	w->path = di.dli_fname ? di.dli_fname : "?";
	w->base = uintptr_t(di.dli_fbase);
	w->symbol = di.dli_sname;
	w->symbol_at = uintptr_t(di.dli_saddr);

	// IDA loads the image at its __TEXT segment's address
	const auto* h = (const mach_header_64*)di.dli_fbase;
	if (h->magic != MH_MAGIC_64) return true;
	const char* at = (const char*)(h + 1);
	for (uint32_t i = 0; i < h->ncmds; i++) {
		const auto* lc = (const load_command*)at;
		if (lc->cmd == LC_SEGMENT_64) {
			const auto* seg = (const segment_command_64*)lc;
			if (std::strcmp(seg->segname, "__TEXT") == 0) {
				w->ida = uintptr_t(seg->vmaddr) + (pc - w->base);
				w->ida_known = true;
				break;
			}
		}
		at += lc->cmdsize;
	}
	return true;
}

/// Reads @p size bytes at @p addr, false instead of faulting
bool safe_read(uintptr_t addr, void* out, size_t size) {
	mach_vm_size_t got = 0;
	return mach_vm_read_overwrite(mach_task_self(), addr, size,
			   mach_vm_address_t(uintptr_t(out)), &got) == KERN_SUCCESS &&
		   got == size;
}

#else

bool where_is(uintptr_t pc, AddrLocation* w) {
	Dl_info di;
	link_map* map = nullptr;
	if (!dladdr1((const void*)pc, &di, (void**)&map, RTLD_DL_LINKMAP) ||
		di.dli_fbase == nullptr)
		return false;
	w->path = di.dli_fname && *di.dli_fname ? di.dli_fname : "(the minihost)";
	w->base = uintptr_t(di.dli_fbase);
	w->symbol = di.dli_sname;
	w->symbol_at = uintptr_t(di.dli_saddr);
	// IDA loads an ELF file at its own addresses: l_addr is how far off
	// they were loaded
	if (map != nullptr) {
		w->ida = pc - uintptr_t(map->l_addr);
		w->ida_known = true;
	}
	return true;
}

#endif

/// The registers the report needs, from the signal's context
struct Regs {
	uintptr_t pc = 0, fp = 0, lr = 0;
	/// What the faulting access did: 'r', 'w', 'x', or 0 if unknown
	char access = 0;
};

[[maybe_unused]] char access_of_esr(uint64_t esr) {
	const unsigned ec = unsigned(esr >> 26) & 0x3f;
	if (ec == 0x20 || ec == 0x21) return 'x'; // instruction abort
	if (ec == 0x24 || ec == 0x25) return esr & (1u << 6) ? 'w' : 'r'; // WnR
	return 0;
}

[[maybe_unused]] char access_of_x86_err(uint64_t err) {
	return err & 0x10 ? 'x' : err & 2 ? 'w' : 'r';
}

Regs regs_of(void* context) {
	Regs r;
	auto* uc = (ucontext_t*)context;
#if defined(__APPLE__) && defined(__x86_64__)
	r.pc = uintptr_t(uc->uc_mcontext->__ss.__rip);
	r.fp = uintptr_t(uc->uc_mcontext->__ss.__rbp);
	r.access = access_of_x86_err(uc->uc_mcontext->__es.__err);
#elif defined(__APPLE__) && defined(__aarch64__)
	r.pc = uintptr_t(arm_thread_state64_get_pc(uc->uc_mcontext->__ss));
	r.fp = uintptr_t(arm_thread_state64_get_fp(uc->uc_mcontext->__ss));
	r.lr = uintptr_t(arm_thread_state64_get_lr(uc->uc_mcontext->__ss));
	r.access = access_of_esr(uc->uc_mcontext->__es.__esr);
#elif defined(__x86_64__)
	r.pc = uintptr_t(uc->uc_mcontext.gregs[REG_RIP]);
	r.fp = uintptr_t(uc->uc_mcontext.gregs[REG_RBP]);
	r.access = access_of_x86_err(uint64_t(uc->uc_mcontext.gregs[REG_ERR]));
#elif defined(__aarch64__)
	r.pc = uintptr_t(uc->uc_mcontext.pc);
	r.fp = uintptr_t(uc->uc_mcontext.regs[29]);
	r.lr = uintptr_t(uc->uc_mcontext.regs[30]);
	// The ESR is in a record of __reserved (struct esr_context)
	const unsigned char* at = uc->uc_mcontext.__reserved;
	const unsigned char* end = at + sizeof(uc->uc_mcontext.__reserved);
	while (at + 8 <= end) {
		uint32_t magic, size;
		std::memcpy(&magic, at, 4);
		std::memcpy(&size, at + 4, 4);
		if (magic == 0 || size < 8) break;
		if (magic == 0x45535201 && size >= 16) { // ESR_MAGIC
			uint64_t esr;
			std::memcpy(&esr, at + 8, 8);
			r.access = access_of_esr(esr);
			break;
		}
		at += size;
	}
#endif
	return r;
}

void describe(
	int sig, const siginfo_t* si, const Regs& r, char* out, size_t size) {
	const char* name = sig == SIGSEGV	? "SIGSEGV"
					   : sig == SIGBUS	? "SIGBUS"
					   : sig == SIGILL	? "SIGILL, illegal instruction"
					   : sig == SIGFPE	? "SIGFPE"
					   : sig == SIGABRT ? "SIGABRT, abort"
					   : sig == SIGTRAP ? "SIGTRAP, trap"
										: "signal";

	if (sig == SIGSEGV || sig == SIGBUS) {
		const char* how = r.access == 'r'	? "reading"
						  : r.access == 'w' ? "writing to"
						  : r.access == 'x' ? "executing"
											: "at";
		const char* why =
			sig == SIGSEGV && si->si_code == SEGV_MAPERR   ? " (not mapped)"
			: sig == SIGSEGV && si->si_code == SEGV_ACCERR ? " (not allowed)"
														   : "";
		std::snprintf(out, size, "%s %s 0x%llx%s", name, how,
			(unsigned long long)uintptr_t(si->si_addr), why);
	} else if (sig == SIGFPE)
		std::snprintf(out, size, "%s, %s", name,
			si->si_code == FPE_INTDIV	? "integer divide by zero"
			: si->si_code == FPE_INTOVF ? "integer overflow"
										: "arithmetic error");
	else
		std::snprintf(out, size, "%s", name);
}

constexpr int SIGNALS[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP };

void on_signal(int sig, siginfo_t* si, void* context) {
	if (g_crashing.exchange(true)) {
		for (;;)
			pause(); // another thread reports: the process ends with it
	}

	const Regs r = regs_of(context);
	char what[160];
	describe(sig, si, r, what, sizeof(what));
	char line[256];
	std::snprintf(
		line, sizeof(line), "crashed: %s, on %s", what, thread_name());
	crash_log(line);

	Stack stack;
	stack.add(r.pc);

#ifdef __APPLE__
	// The frame pointer chain: [fp] the caller's fp, [fp+8] the return
	// address. Apple's ABIs keep it.
	uintptr_t fp = r.fp;
#ifdef __aarch64__
	constexpr uintptr_t ADDRESS = 0x00007fffffffffffull; // no PAC bits
	// A leaf function keeps its return address in lr, not in a frame
	const uintptr_t lr = r.lr & ADDRESS;
	uintptr_t top[2];
	if (lr != 0 &&
		(!safe_read(fp, top, sizeof(top)) || (top[1] & ADDRESS) != lr))
		stack.add(lr);
#endif
	while (!stack.full() && fp != 0 && (fp & 7) == 0) {
		uintptr_t frame[2];
		if (!safe_read(fp, frame, sizeof(frame))) break;
		uintptr_t ret = frame[1];
#ifdef __aarch64__
		ret &= ADDRESS;
#endif
		if (ret == 0) break;
		stack.add(ret);
		// The chain goes up the stack
		if (frame[0] <= fp || frame[0] - fp > (16u << 20)) break;
		fp = frame[0];
	}
#else
	// The unwinder steps over the signal's frame to the faulting pc: the
	// frames start there
	void* frames[MAX_FRAMES + 8];
	const int got = backtrace(frames, MAX_FRAMES + 8);
	int from = -1;
	for (int i = 0; i < got && from < 0; i++)
		if (uintptr_t(frames[i]) == r.pc) from = i + 1;
	if (from < 0) {
		crash_log("  (the faulting frame isn't in the unwound stack: the "
				  "frames below are the handler's and may miss some)");
		from = 1;
	}
	for (int i = from; i < got && !stack.full(); i++)
		stack.add(uintptr_t(frames[i]));
#endif

	stack.end();
	log_footer();

	// Ends the process as the signal would have, once this returns
	signal(sig, SIG_DFL);
	raise(sig);
}

#endif

} // namespace

void prepare_thread_for_crashes() {
#ifdef _WIN32
	// Room for the filter once the stack has overflowed
	ULONG guarantee = 64 * 1024;
	SetThreadStackGuarantee(&guarantee);
#else
	static thread_local bool done = false;
	if (done) return;
	done = true;

	const size_t size = 128 * 1024;
	stack_t ss = {};
	ss.ss_sp = std::malloc(size); // for the thread's life
	ss.ss_size = size;
	if (ss.ss_sp != nullptr) sigaltstack(&ss, nullptr);
#endif
}

void install_crash_handler(const std::string& plugin_binary) {
	std::snprintf(
		g_plugin_path, sizeof(g_plugin_path), "%s", plugin_binary.c_str());
	prepare_thread_for_crashes();

	AddrLocation self;
	if (where_is(reinterpret_cast<uintptr_t>(&install_crash_handler), &self))
		g_self_base = self.base;

#ifdef _WIN32
	SetUnhandledExceptionFilter(on_exception);
#else
#ifndef __APPLE__
	// The first backtrace() loads the unwinder: not while crashing
	void* warm[2];
	backtrace(warm, 2);
#endif
	struct sigaction sa = {};
	sa.sa_sigaction = on_signal;
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
	sigemptyset(&sa.sa_mask);
	for (int sig : SIGNALS)
		sigaction(sig, &sa, nullptr);
#endif
}

} // namespace rv::host
