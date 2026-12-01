#include "stdafx.h"
#pragma hdrstop
#include "NET_utils.h"
#include <atomic>


// ---NET_Packet
// reading
void NET_Packet::read_start()
{
	r_pos = 0;
}

u32 NET_Packet::r_begin(u16& type) // returns time of receiving
{
	r_pos = 0;
	r_u16(type);

	return timeReceive;
}

void NET_Packet::w_seek(u32 pos, const void* p, u32 count)
{
	VERIFY(p && count && (pos + count <= B.count));
	if (pos + count > B.count)
	{
		w_overflow = true;
		return;
	}
	CopyMemory(&B.data[pos], p, count);
	//. INI_ASSERT (w_seek)
}

static thread_local NET_PacketReadScope* s_read_scope = nullptr;

NET_PacketReadScope::NET_PacketReadScope(LPCSTR what_, LPCSTR name_, LPCSTR section_, u16 id_)
	: what(what_), name(name_), section(section_), id(id_), prev(s_read_scope)
{
	s_read_scope = this;
}

NET_PacketReadScope::~NET_PacketReadScope()
{
	s_read_scope = prev;
}

// Read past the end of the data. Release builds had no check and read whatever followed (another packet's
// bytes, or past the buffer). Seen on a new game: physic objects whose flags say saved bone data follows
// when it does not, so this is not always a damaged save.
// Logged, rate limited: one line per object inside a NET_PacketReadScope, the first 20 lines,
// then a running count of all events at 100, 1000, 10000...
static void log_read_overrun(LPCSTR op, u32 pos, u32 size, u32 wanted)
{
	static std::atomic<u32> events{0};
	static std::atomic<u32> lines{0};
	const u32 n = ++events;
	NET_PacketReadScope* scope = s_read_scope;
	const bool first_in_scope = !scope || scope->overruns++ == 0;
	if (first_in_scope && lines.fetch_add(1) < 20)
	{
		if (scope)
			Msg("! NET_Packet: %s past the end of the %s data of '%s' [%s] id %u (pos %u, size %u, wanted %u); missing values read as zero",
				op, scope->what, scope->name ? scope->name : "", scope->section ? scope->section : "", u32(scope->id), pos, size, wanted);
		else
			Msg("! NET_Packet: %s past the end of the data (pos %u, size %u, wanted %u); missing values read as zero",
				op, pos, size, wanted);
	}

	u32 p = 100;
	while (p < n && p <= 100000000)
		p *= 10;
	if (p == n)
		Msg("! NET_Packet: %u reads past the end of the data so far (only the first 20 lines are logged)", n);
}

void NET_Packet::r_overrun(void* p, u32 count)
{
	// What is there is copied, the rest is zero, and reading stops at the end of the data
	const u32 avail = r_avail();
	log_read_overrun("read", r_pos, B.count, count);
	CopyMemory(p, &B.data[r_pos], avail);
	ZeroMemory((u8*)p + avail, count - avail);
	r_pos = r_end();
}

bool NET_Packet::r_string_len(u32& len)
{
	// Length of the string at r_pos, without running past the end of the data. False if it has no terminator there.
	const u32 avail = r_avail();
	const void* zero = memchr(&B.data[r_pos], 0, avail);
	len = zero ? u32((const BYTE*)zero - &B.data[r_pos]) : avail;
	if (!zero)
		log_read_overrun("string", r_pos, B.count, avail + 1);
	return zero != nullptr;
}

void NET_Packet::r_seek(u32 pos)
{
	//AVO: changed changed condition to <= as all net packet script utils are using r_seek(0) to read the entire packet.
	//VERIFY(pos < B.count);
	if (pos > r_end())
	{
		log_read_overrun("seek", pos, B.count, 0);
		pos = r_end();
	}
	r_pos = pos;
}

u32 NET_Packet::r_tell()
{
	return r_pos;
}

BOOL NET_Packet::r_eof()
{
	return (r_pos >= B.count);
}

u32 NET_Packet::r_elapsed()
{
	return (B.count - r_pos);
}

void NET_Packet::r_advance(u32 size)
{
	if (size > r_avail())
	{
		log_read_overrun("advance", r_pos, B.count, size);
		r_pos = r_end();
		return;
	}
	r_pos += size;
}

// reading - utilities
void NET_Packet::r_vec3(Fvector& A)
{
	r(&A, sizeof(Fvector));
} // vec3

void NET_Packet::r_vec4(Fvector4& A)
{
	r(&A, sizeof(Fvector4));
} // vec4

void NET_Packet::r_float(float& A)
{
	r(&A, sizeof(float));
} // float

void NET_Packet::r_u64(u64& A)
{
	r(&A, sizeof(u64));
} // qword (8b)

void NET_Packet::r_s64(s64& A)
{
	r(&A, sizeof(s64));
} // qword (8b)

void NET_Packet::r_u32(u32& A)
{
	r(&A, sizeof(u32));
} // dword (4b)

void NET_Packet::r_s32(s32& A)
{
	r(&A, sizeof(s32));
} // dword (4b)

void NET_Packet::r_u16(u16& A)
{
	r(&A, sizeof(u16));
} // word (2b)

void NET_Packet::r_s16(s16& A)
{
	r(&A, sizeof(s16));
} // word (2b)

void NET_Packet::r_u8(u8& A)
{
	r(&A, sizeof(u8));
} // byte (1b)

void NET_Packet::r_s8(s8& A)
{
	r(&A, sizeof(s8));
} // byte (1b)

// IReader compatibility
Fvector NET_Packet::r_vec3()
{
	Fvector A;
	r_vec3(A);
	return (A);
}

Fvector4 NET_Packet::r_vec4()
{
	Fvector4 A;
	r_vec4(A);
	return (A);
}

float NET_Packet::r_float_q8(float min, float max)
{
	float A;
	r_float_q8(A, min, max);
	return A;
}

float NET_Packet::r_float_q16(float min, float max)
{
	float A;
	r_float_q16(A, min, max);
	return A;
}

float NET_Packet::r_float()
{
	float A;
	r_float(A);
	return (A);
} // float

u64 NET_Packet::r_u64()
{
	u64 A;
	r_u64(A);
	return (A);
} // qword (8b)

s64 NET_Packet::r_s64()
{
	s64 A;
	r_s64(A);
	return (A);
} // qword (8b)

u32 NET_Packet::r_u32()
{
	u32 A;
	r_u32(A);
	return (A);
} // dword (4b)

s32 NET_Packet::r_s32()
{
	s32 A;
	r_s32(A);
	return (A);
} // dword (4b)

u16 NET_Packet::r_u16()
{
	u16 A;
	r_u16(A);
	return (A);
} // word (2b)

s16 NET_Packet::r_s16()
{
	s16 A;
	r_s16(A);
	return (A);
} // word (2b)

u8 NET_Packet::r_u8()
{
	u8 A;
	r_u8(A);
	return (A);
} // byte (1b)

s8 NET_Packet::r_s8()
{
	s8 A;
	r_s8(A);
	return (A);
}

void NET_Packet::r_float_q16(float& A, float min, float max)
{
	u16 val;
	r_u16(val);
	A = (float(val) * (max - min)) / 65535.f + min; // floating-point-error possible
	VERIFY((A >= min - EPS_S) && (A <= max + EPS_S));
}

void NET_Packet::r_float_q8(float& A, float min, float max)
{
	u8 val;
	r_u8(val);
	A = (float(val) / 255.0001f) * (max - min) + min; // floating-point-error possible
	VERIFY((A >= min) && (A <= max));
}

void NET_Packet::r_angle16(float& A)
{
	r_float_q16(A, 0, PI_MUL_2);
}

void NET_Packet::r_angle8(float& A)
{
	r_float_q8(A, 0, PI_MUL_2);
}

void NET_Packet::r_dir(Fvector& A)
{
	u16 t;
	r_u16(t);
	pvDecompress(A, t);
}

void NET_Packet::r_sdir(Fvector& A)
{
	u16 t;
	float s;
	r_u16(t);
	r_float(s);
	pvDecompress(A, t);
	A.mul(s);
}

// String reads stop at the end of the data: a string with no terminator there was read with
// xr_strlen into whatever followed, and r_stringZ(LPSTR) then copied all of it.
void NET_Packet::r_stringZ(LPSTR S)
{
	LPCSTR data = LPCSTR(&B.data[r_pos]);
	u32 len;
	const bool terminated = r_string_len(len);
	CopyMemory(S, data, len);
	S[len] = 0;
	r_pos += len + (terminated ? 1 : 0);
}

void NET_Packet::r_stringZ(xr_string& dest)
{
	LPCSTR data = LPCSTR(&B.data[r_pos]);
	u32 len;
	const bool terminated = r_string_len(len);
	dest.assign(data, len);
	r_pos += len + (terminated ? 1 : 0);
}

void NET_Packet::r_stringZ(shared_str& dest)
{
	LPCSTR data = LPCSTR(&B.data[r_pos]);
	u32 len;
	const bool terminated = r_string_len(len);
	if (terminated)
		dest = data;
	else
		dest = xr_string(data, len).c_str();
	r_pos += len + (terminated ? 1 : 0);
}

void NET_Packet::skip_stringZ()
{
	u32 len;
	const bool terminated = r_string_len(len);
	r_pos += len + (terminated ? 1 : 0);
}

void NET_Packet::r_matrix(Fmatrix& M)
{
	r_vec3(M.i);
	M._14_ = 0;
	r_vec3(M.j);
	M._24_ = 0;
	r_vec3(M.k);
	M._34_ = 0;
	r_vec3(M.c);
	M._44_ = 1;
}

void NET_Packet::r_clientID(ClientID& C)
{
	u32 tmp;
	r_u32(tmp);
	C.set(tmp);
}

void NET_Packet::r_stringZ_s(LPSTR string, u32 const size)
{
	LPCSTR data = LPCSTR(B.data + r_pos);
	u32 length;
	const bool terminated = r_string_len(length); // bounded: xr_strlen could run past the data
	R_ASSERT2((length + 1) <= size, "buffer overrun");
	CopyMemory(string, data, length);
	string[length] = 0;
	r_pos += length + (terminated ? 1 : 0);
}
