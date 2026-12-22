-- Slop-Ray Ground Blood Wallmark Fix
-- Restores smooth hardware alpha blending instead of Atmospherics 2.69 opaque screen-door
-- dithering, while keeping RGB-only color writes so surface gloss/wetness in rt_Color.a
-- is preserved cleanly.

function normal(shader, t_base, t_second, t_detail)
	shader 	: begin("effects_wallmark_blood", "effects_wallmark_blood")
			: sorting(3, false)
			: blend(true, blend.srcalpha, blend.invsrcalpha)
			: zb(true, false)
			: fog(false)
			: wmark(true)

	shader:dx10texture	("s_base", t_base)

	shader:dx10sampler	("smp_base")
	shader:dx10sampler	("smp_rtlinear")
	shader:dx10color_write_enable(true, true, true, false)
end
