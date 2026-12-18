#pragma once

#ifdef _MSC_VER
#pragma warning( disable : 4100 ) //unreferenced formal parameter
#pragma warning( disable : 4244 ) //conversion from 'x' to 'y', possible loss of data
#pragma warning( disable : 4245 ) //conversion from 'x' to 'y', signed/unsigned mismatch
#endif 

#ifdef __clang__
//TODO, fix warnings and remove this
#pragma clang diagnostic ignored "-Wswitch"
#endif

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <memory>
#include <optional>

#include <iostream>
#include <iomanip>
#include <fstream>
#include <string>
#include <cctype>
#include <cmath>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <list>
#include <atomic>
#include <thread>
#include <deque>
#include <algorithm>
#include <assert.h>

#include "Utilities/UTF8Util.h"

#ifdef _MSC_VER
	#define __noinline __declspec(noinline)
#elif !defined(__MINGW32__) && (defined(__clang__) || defined(__GNUC__))
	#define __noinline __attribute__((noinline))
	// Some headers have functions marked as `__forceinline` but don't provide the bodies;
	// it fails to compile when LTO is not enabled.
	#ifdef HAVE_LTO
		#define __forceinline __attribute__((always_inline)) inline
	#else
		#define __forceinline inline
	#endif
#else
	#define __forceinline inline
	#define __noinline
#endif

//RetroPlug: always inlined, whatever a profile says, for a function whose body every caller's file sees. Without
//HAVE_LTO (which no build here defines) __forceinline is a plain inline hint, and PGO then inlines a call only when the
//training ran it often: a per-cycle call whose cart the training lacks, or a hot loop its caller enters rarely, stays
//a call.
#if defined(_MSC_VER)
	#define RP_ALWAYS_INLINE __forceinline
#elif defined(__clang__) || defined(__GNUC__)
	#define RP_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
	#define RP_ALWAYS_INLINE inline
#endif

using std::vector;
using std::unordered_map;
using std::unordered_set;
using std::shared_ptr;
using std::unique_ptr;
using std::weak_ptr;
using std::ios;
using std::istream;
using std::ostream;
using std::stringstream;
using utf8::ifstream;
using utf8::ofstream;
using std::list;
using std::max;
using std::string;
using std::atomic_flag;
using std::atomic;
using std::thread;
using std::deque;
using std::optional;
