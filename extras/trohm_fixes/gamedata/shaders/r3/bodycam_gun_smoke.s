function normal(shader, t_base, t_second, t_detail)
    shader:begin("bodycam_gun_smoke", "bodycam_gun_smoke")
        :zb(false, false):blend(true, blend.srcalpha, blend.invsrcalpha):sorting(2, true)
    shader:dx10texture("s_gun_smoke_density", t_base)
    shader:dx10texture("s_position", "$user$position")
    shader:dx10sampler("smp_nofilter")
    shader:dx10sampler("smp_linear")
end
