function normal(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "svp_laser_dot_composite")
	: zb(false, false)
	: blend(true, blend.one, blend.one)
	shader:dx10texture("s_laser_dot", "$user$svp_laser_dot")
	shader:dx10sampler("smp_nofilter")
end
