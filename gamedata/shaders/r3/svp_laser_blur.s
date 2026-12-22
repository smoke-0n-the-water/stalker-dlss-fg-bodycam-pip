function normal(shader, t_base, t_second, t_detail)
	shader:begin("stub_notransform_t", "svp_laser_blur")
	: zb(false, false)
	: blend(true, blend.one, blend.one)
	shader:dx10texture("s_laser_beam", "$user$svp_laser_beam")
	shader:dx10sampler("smp_base")
end
