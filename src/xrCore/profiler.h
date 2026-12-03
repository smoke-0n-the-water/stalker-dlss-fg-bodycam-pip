#pragma once

// Profiler backends
#define PROFILER_NONE   (0)
#define PROFILER_OPTICK (1)

// Set active profiler backend.
//
// NOTE on the valueless defines in the vcxproj files: the ProfiledDX11 / Verified*
// configurations pass plain "XRCORE_PROFILER" with no value. MSVC (and gcc/clang)
// give such a symbol the value 1, so the guard below does NOT fire and the test
// "XRCORE_PROFILER == PROFILER_OPTICK" reduces to 1 == (1) -- true. Those configs
// therefore enable Optick by accident rather than by intent, and would silently
// stop working if PROFILER_OPTICK were ever renumbered. Do not copy that pattern:
// pass the value explicitly, e.g.
//     /DXRCORE_PROFILER=PROFILER_OPTICK
// which is what the DX11-AVX configurations do via the MSBuild property
// XrProfilerDefines (empty by default -> PROFILER_NONE, i.e. an uninstrumented
// build identical to the shipping one):
//     msbuild engine-vs2022.sln /p:Configuration=DX11-AVX ^
//             /p:XrProfilerDefines=XRCORE_PROFILER=PROFILER_OPTICK
#if !defined(XRCORE_PROFILER)
    #define XRCORE_PROFILER PROFILER_NONE
//  #define XRCORE_PROFILER PROFILER_OPTICK
#endif

// Implement profiler macro interface
#if XRCORE_PROFILER == PROFILER_OPTICK
#	include "../3rd party/optick-git/src/optick.h"
#	include <atomic>
#	include <cstdio>
#	include <mutex>
#	include <string>
#	include <unordered_map>

namespace xrProfiler
{
	// Whether this thread has its name in the profiler, and whether it is dropped when the thread exits
	struct ThreadRecord
	{
		bool named = false;
		bool owned = false;
		~ThreadRecord()
		{
			if (owned)
				::Optick::UnRegisterThread(false);
		}
	};

	inline ThreadRecord& thread_record()
	{
		static thread_local ThreadRecord record;
		return record;
	}

	// Threads keep the first name they get
	inline void RegisterThread(const char* name)
	{
		ThreadRecord& r = thread_record();
		if (r.named)
			return;
		r.named = true;
		r.owned = true;

		// Repeated names get a number, a new thread with a dead thread's name and id would reuse its Optick entry
		static std::mutex lock;
		static std::unordered_map<std::string, unsigned> uses;
		unsigned n;
		{
			std::lock_guard<std::mutex> guard(lock);
			n = ++uses[name];
		}
		if (n == 1)
		{
			::Optick::RegisterThread(name);
			return;
		}
		char numbered[256];
		snprintf(numbered, sizeof(numbered), "%s %u", name, n);
		::Optick::RegisterThread(numbered);
	}

	// Pool workers take a numbered name before the first engine task they run
	inline void RegisterWorker()
	{
		if (thread_record().named)
			return;
		static std::atomic<unsigned> count = 0;
		char name[32];
		snprintf(name, sizeof(name), "PPL Worker %u", ++count);
		RegisterThread(name);
	}

	// Optick registers the frame thread itself
	inline void MainThread()
	{
		thread_record().named = true;
	}

}

#	define PROF_THREAD(Name) ::xrProfiler::RegisterThread(Name);
#	define PROF_START_CAPTURE(...) OPTICK_START_CAPTURE(__VA_ARGS__)
#	define PROF_STOP_CAPTURE() OPTICK_STOP_CAPTURE()
#	define PROF_SAVE_CAPTURE(Name) OPTICK_SAVE_CAPTURE(Name)
// Capture modes for PROF_START_CAPTURE.
//   LIGHT = instrumentation markers + tags only. No ETW, so no Administrator
//           rights needed and no kernel tracing session is opened.
//   FULL  = Optick's own default: adds autosampling, context switches, syscalls
//           and other-process events. All of those are ETW and REQUIRE the game
//           to run elevated; without elevation the tracer silently collects
//           nothing while the instrumentation part still works.
// (the casts are needed because Mode::Type members OR together as int)
#	define PROF_MODE_LIGHT ((::Optick::Mode::Type)(::Optick::Mode::INSTRUMENTATION | ::Optick::Mode::TAGS))
#	define PROF_MODE_FULL  ((::Optick::Mode::Type)(::Optick::Mode::DEFAULT))
#	define PROF_IS_ACTIVE() (::Optick::IsActive())
#	define PROF_FRAME(Name) ::xrProfiler::MainThread(); OPTICK_FRAME(Name)
// Variadic: a lot of call sites use the bare PROF_EVENT(), which OPTICK_EVENT
// supports (the event is then named after the enclosing function). Declaring a
// single parameter here made every one of those a C4003 warning.
#	define PROF_EVENT(...) OPTICK_EVENT(__VA_ARGS__)
// MSVC sign-extends Optick's colour over the filter bits, so the mask is rebuilt from the filter
#	define PROF_CAT(X) ::Optick::Category::Type((1ull << (::Optick::Filter::X + 32)) | uint32_t(::Optick::Category::X))
#	define PROF_TAG(Name, Value) OPTICK_TAG(Name, Value)
#	define PROF_EVENT_DYNAMIC(...)	 static ::Optick::EventDescription* OPTICK_CONCAT(autogen_description_, __LINE__) = nullptr; \
							 OPTICK_CONCAT(autogen_description_, __LINE__) = ::Optick::CreateDescription(OPTICK_FUNC, __FILE__, __LINE__, ##__VA_ARGS__); \
							 ::Optick::Event OPTICK_CONCAT(autogen_event_, __LINE__)( *(OPTICK_CONCAT(autogen_description_, __LINE__)) ); 
#	define START_PROFILE(...) { PROF_EVENT(__VA_ARGS__)
#	define STOP_PROFILE		}
#else
#	define START_PROFILE(...) {
#	define STOP_PROFILE		}

#	define PROF_THREAD(Name)
#	define PROF_START_CAPTURE(...)
#	define PROF_STOP_CAPTURE()
#	define PROF_SAVE_CAPTURE(Name)
#	define PROF_MODE_LIGHT (0)
#	define PROF_MODE_FULL  (0)
#	define PROF_IS_ACTIVE() (false)
#	define PROF_FRAME(Name)
#	define PROF_EVENT(...)
#	define PROF_CAT(X)
#	define PROF_TAG(Name, Value)
#	define PROF_EVENT_DYNAMIC(...) {};
#endif

// Quark's Tracy zone-text hook; Optick has no equivalent, so it is a no-op here.
#ifndef PROF_TEXT
#	define PROF_TEXT(Text)
#endif
