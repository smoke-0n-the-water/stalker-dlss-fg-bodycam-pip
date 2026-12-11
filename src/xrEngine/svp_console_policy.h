#pragma once

#include "xr_ioc_cmd.h"

// settable for the session, never written to user.ltx
class CCC_SvpVolatileFloat final : public CCC_Float
{
public:
	CCC_SvpVolatileFloat(LPCSTR name, float* value, float minimum, float maximum) : CCC_Float(name, value, minimum, maximum) {}

	void Save(IWriter*) override {}
};

// read-only tuning value; ours (sharpen falloff/inner, NVG bleach/sensitivity), V0.4 dropped those cvars
class CCC_SvpInternalFloat final : public CCC_Float
{
public:
	CCC_SvpInternalFloat(LPCSTR name, float* value, float minimum, float maximum)
		: CCC_Float(name, value, minimum, maximum)
	{
	}

	void Execute(LPCSTR args) override
	{
#if defined(SVP_INTERNAL_TUNING)
		CCC_Float::Execute(args);
#else
		const float requested = float(atof(args));
		if (requested < min - EPS || requested > max + EPS)
			InvalidSyntax();
#endif
	}

	void Info(TInfo& info) override
	{
#if defined(SVP_INTERNAL_TUNING)
		CCC_Float::Info(info);
#else
		xr_strcpy(info, "read only tuning value");
#endif
	}

	void Save(IWriter*) override
	{
	}
};
