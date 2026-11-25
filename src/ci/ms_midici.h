#pragma once
// Microsoft's MIDI-CI parser and message builders (vendored, MIT, unmodified).
// See third_party/microsoft/README.md. They use SAL annotations without
// including <sal.h>; off Windows a few empty stand-ins are enough.

#if defined(__has_include)
#if __has_include(<sal.h>)
#include <sal.h>
#define ALEMBIC_HAVE_SAL 1
#endif
#endif
#ifndef ALEMBIC_HAVE_SAL
#define _In_
#define _In_opt_
#define _In_reads_(...)
#define _In_reads_opt_(...)
#define _Out_
#define _Out_opt_
#define _Out_writes_(...)
#define _Out_writes_opt_(...)
#define _Out_writes_bytes_to_opt_(...)
#define _Out_writes_to_opt_(...)
#define _Inout_
#endif

#if defined(_MSC_VER)
#pragma warning(push, 3)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "third_party/microsoft/MidiCiMessage.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace alembic::ci {
namespace ms = ::WindowsMidiServicesCapabilityInquiry;
}
