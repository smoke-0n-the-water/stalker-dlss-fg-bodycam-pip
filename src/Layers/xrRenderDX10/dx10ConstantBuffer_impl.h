#ifndef	dx10ConstantBuffer_impl_included
#define	dx10ConstantBuffer_impl_included
#pragma once

IC Fvector4* dx10ConstantBuffer::Access(u16 offset)
{
	//	Check buffer size in client code: don't know if actual data will cross
	//	buffer boundaries.
	VERIFY(offset<(int)m_uiBufferSize);
	BYTE* res = ((BYTE*)m_pBufferData) + offset;
	return (Fvector4*)res;
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fmatrix& A)
{
	VERIFY(RC_float == C->type);

	Fvector4* it = Access(L.index);
	Fvector4 tmp[4];
	u32 rows = 0;
	switch (L.cls)
	{
	case RC_2x4:
		VERIFY(u32((u32)L.index+2*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		rows = 2;
		break;
	case RC_3x4:
		VERIFY(u32((u32)L.index+3*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		tmp[2].set(A._13, A._23, A._33, A._43);
		rows = 3;
		break;
	case RC_4x4:
		VERIFY(u32((u32)L.index+4*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		tmp[2].set(A._13, A._23, A._33, A._43);
		tmp[3].set(A._14, A._24, A._34, A._44);
		rows = 4;
		break;
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
	const size_t bytes = rows * lineSize;
	if (m_bChanged || 0 != memcmp(it, tmp, bytes))
	{
		CopyMemory(it, tmp, bytes);
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, const Fvector4& A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls || RC_1x1 == L.cls);

	float* it = (float*)Access(L.index);

	size_t count = 4;
	switch (L.cls)
	{
	case RC_1x1:
		count = 1;
		break;
	case RC_1x2:
		count = 2;
		break;
	case RC_1x3:
		count = 3;
		break;
	case RC_1x4:
		count = 4;
		break;
	default:
		break;
	}

	const size_t bytes = count * sizeof(float);
	VERIFY(u32((u32)L.index+bytes) <= m_uiBufferSize);
	if (m_bChanged || 0 != memcmp(it, &A[0], bytes))
	{
		CopyMemory(it, &A[0], bytes);
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, float A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x1 == L.cls);
	float* it = (float*)Access(L.index);
	VERIFY(u32((u32)L.index+sizeof(float)) <= m_uiBufferSize);
	if (m_bChanged || 0 != memcmp(it, &A, sizeof(float)))
	{
		*it = A;
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::set(R_constant* C, R_constant_load& L, int A)
{
	VERIFY(RC_int == C->type);
	VERIFY(RC_1x1 == L.cls);
	int* it = (int*)Access(L.index);
	VERIFY(u32((u32)L.index+sizeof(int)) <= m_uiBufferSize);
	if (m_bChanged || *it != A)
	{
		*it = A;
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fmatrix& A)
{
	VERIFY(RC_float == C->type);
	u32 base = 0;
	u32 rows = 0;
	Fvector4 tmp[4];
	switch (L.cls)
	{
	case RC_2x4:
		base = (u32)L.index + 2 * lineSize * e;
		VERIFY((base+2*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		rows = 2;
		break;
	case RC_3x4:
		base = (u32)L.index + 3 * lineSize * e;
		VERIFY((base+3*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		tmp[2].set(A._13, A._23, A._33, A._43);
		rows = 3;
		break;
	case RC_4x4:
		base = (u32)L.index + 4 * lineSize * e;
		VERIFY((base+4*lineSize) <= m_uiBufferSize);
		tmp[0].set(A._11, A._21, A._31, A._41);
		tmp[1].set(A._12, A._22, A._32, A._42);
		tmp[2].set(A._13, A._23, A._33, A._43);
		tmp[3].set(A._14, A._24, A._34, A._44);
		rows = 4;
		break;
	default:
#ifdef DEBUG
		Debug.fatal		(DEBUG_INFO,"Invalid constant run-time-type for '%s'",*C->name);
#else
		NODEFAULT;
#endif
	}
	Fvector4* it = Access((u16)base);
	const size_t bytes = rows * lineSize;
	if (m_bChanged || 0 != memcmp(it, tmp, bytes))
	{
		CopyMemory(it, tmp, bytes);
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::seta(R_constant* C, R_constant_load& L, u32 e, const Fvector4& A)
{
	VERIFY(RC_float == C->type);
	VERIFY(RC_1x4 == L.cls || RC_1x3 == L.cls || RC_1x2 == L.cls);

	static const u16 lineSize = 4 * sizeof(float);
	u32 base = (u32)L.index + lineSize * e;
	Fvector4* it = Access((u16)base);
	VERIFY((base+lineSize) <= m_uiBufferSize);
	if (m_bChanged || 0 != memcmp(it, &A, lineSize))
	{
		it->set(A);
		m_bChanged = true;
	}
}

IC void dx10ConstantBuffer::set_bytes(R_constant_load& L, const void* data, u32 bytes)
{
	VERIFY((u32)L.index + L.size <= m_uiBufferSize);
	BYTE* it = (BYTE*)Access(L.index);
	const u32 copied = _min(bytes, L.size);
	const u32 tail = L.size - copied;
	if (!m_bChanged)
	{
		bool diff = (copied && 0 != memcmp(it, data, copied));
		if (!diff && tail)
		{
			for (u32 i = 0; i < tail; ++i)
			{
				if (it[copied + i] != 0)
				{
					diff = true;
					break;
				}
			}
		}
		if (!diff)
			return;
	}
	if (copied) CopyMemory(it, data, copied);
	if (tail) ZeroMemory(it + copied, tail);
	m_bChanged = true;
}

IC void* dx10ConstantBuffer::AccessDirect(R_constant_load& L, u32 DataSize)
{
	//	Check buffer size in client code: don't know if actual data will cross
	//	buffer boundaries.
	VERIFY(L.index<(int)m_uiBufferSize);
	BYTE* res = ((BYTE*)m_pBufferData) + L.index;

	if ((u32)L.index + DataSize <= m_uiBufferSize)
	{
		m_bChanged = true;
		return res;
	}
	else return 0;
}

#endif	//	dx10ConstantBuffer_impl_included
