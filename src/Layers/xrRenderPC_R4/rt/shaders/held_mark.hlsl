// RT sun shadows: hands and gun, once more into the copy of the G-buffer's positions the rays start from. A depth below zero
// tells them apart; the depth test leaves out everything else.
#include "common.h"

float4 main(p_screen I) : SV_Target0
{
	const float4 p = s_position.Load(int3(I.hpos.xy, 0));
	return float4(p.xy, -p.z, p.w);
}
