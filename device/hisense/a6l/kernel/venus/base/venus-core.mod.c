#include <linux/module.h>
#include <linux/export-internal.h>
#include <linux/compiler.h>

MODULE_INFO(name, KBUILD_MODNAME);

__visible struct module __this_module
__section(".gnu.linkonce.this_module") = {
	.name = KBUILD_MODNAME,
	.init = init_module,
#ifdef CONFIG_MODULE_UNLOAD
	.exit = cleanup_module,
#endif
	.arch = MODULE_ARCH_INIT,
};

KSYMTAB_DATA(venus_a6l_marks, "");
SYMBOL_FLAGS(venus_a6l_marks, 0x01);
KSYMTAB_FUNC(venus_close_common, "");
SYMBOL_FLAGS(venus_close_common, 0x01);
KSYMTAB_FUNC(venus_helper_check_codec, "");
SYMBOL_FLAGS(venus_helper_check_codec, 0x01);
KSYMTAB_FUNC(venus_helper_queue_dpb_bufs, "");
SYMBOL_FLAGS(venus_helper_queue_dpb_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_free_dpb_bufs, "");
SYMBOL_FLAGS(venus_helper_free_dpb_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_alloc_dpb_bufs, "");
SYMBOL_FLAGS(venus_helper_alloc_dpb_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_intbufs_alloc, "");
SYMBOL_FLAGS(venus_helper_intbufs_alloc, 0x01);
KSYMTAB_FUNC(venus_helper_intbufs_free, "");
SYMBOL_FLAGS(venus_helper_intbufs_free, 0x01);
KSYMTAB_FUNC(venus_helper_intbufs_realloc, "");
SYMBOL_FLAGS(venus_helper_intbufs_realloc, 0x01);
KSYMTAB_FUNC(venus_helper_get_ts_metadata, "");
SYMBOL_FLAGS(venus_helper_get_ts_metadata, 0x01);
KSYMTAB_FUNC(venus_helper_unregister_bufs, "");
SYMBOL_FLAGS(venus_helper_unregister_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_get_bufreq, "");
SYMBOL_FLAGS(venus_helper_get_bufreq, 0x01);
KSYMTAB_FUNC(venus_helper_get_profile_level, "");
SYMBOL_FLAGS(venus_helper_get_profile_level, 0x01);
KSYMTAB_FUNC(venus_helper_set_profile_level, "");
SYMBOL_FLAGS(venus_helper_set_profile_level, 0x01);
KSYMTAB_FUNC(venus_helper_get_framesz_raw, "");
SYMBOL_FLAGS(venus_helper_get_framesz_raw, 0x01);
KSYMTAB_FUNC(venus_helper_get_framesz, "");
SYMBOL_FLAGS(venus_helper_get_framesz, 0x01);
KSYMTAB_FUNC(venus_helper_set_input_resolution, "");
SYMBOL_FLAGS(venus_helper_set_input_resolution, 0x01);
KSYMTAB_FUNC(venus_helper_set_output_resolution, "");
SYMBOL_FLAGS(venus_helper_set_output_resolution, 0x01);
KSYMTAB_FUNC(venus_helper_set_work_mode, "");
SYMBOL_FLAGS(venus_helper_set_work_mode, 0x01);
KSYMTAB_FUNC(venus_helper_set_format_constraints, "");
SYMBOL_FLAGS(venus_helper_set_format_constraints, 0x01);
KSYMTAB_FUNC(venus_helper_set_num_bufs, "");
SYMBOL_FLAGS(venus_helper_set_num_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_set_raw_format, "");
SYMBOL_FLAGS(venus_helper_set_raw_format, 0x01);
KSYMTAB_FUNC(venus_helper_set_color_format, "");
SYMBOL_FLAGS(venus_helper_set_color_format, 0x01);
KSYMTAB_FUNC(venus_helper_set_multistream, "");
SYMBOL_FLAGS(venus_helper_set_multistream, 0x01);
KSYMTAB_FUNC(venus_helper_set_dyn_bufmode, "");
SYMBOL_FLAGS(venus_helper_set_dyn_bufmode, 0x01);
KSYMTAB_FUNC(venus_helper_set_bufsize, "");
SYMBOL_FLAGS(venus_helper_set_bufsize, 0x01);
KSYMTAB_FUNC(venus_helper_get_opb_size, "");
SYMBOL_FLAGS(venus_helper_get_opb_size, 0x01);
KSYMTAB_FUNC(venus_helper_release_buf_ref, "");
SYMBOL_FLAGS(venus_helper_release_buf_ref, 0x01);
KSYMTAB_FUNC(venus_helper_acquire_buf_ref, "");
SYMBOL_FLAGS(venus_helper_acquire_buf_ref, 0x01);
KSYMTAB_FUNC(venus_helper_find_buf, "");
SYMBOL_FLAGS(venus_helper_find_buf, 0x01);
KSYMTAB_FUNC(venus_helper_change_dpb_owner, "");
SYMBOL_FLAGS(venus_helper_change_dpb_owner, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_buf_init, "");
SYMBOL_FLAGS(venus_helper_vb2_buf_init, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_buf_prepare, "");
SYMBOL_FLAGS(venus_helper_vb2_buf_prepare, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_buf_queue, "");
SYMBOL_FLAGS(venus_helper_vb2_buf_queue, 0x01);
KSYMTAB_FUNC(venus_helper_buffers_done, "");
SYMBOL_FLAGS(venus_helper_buffers_done, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_stop_streaming, "");
SYMBOL_FLAGS(venus_helper_vb2_stop_streaming, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_queue_error, "");
SYMBOL_FLAGS(venus_helper_vb2_queue_error, 0x01);
KSYMTAB_FUNC(venus_helper_process_initial_cap_bufs, "");
SYMBOL_FLAGS(venus_helper_process_initial_cap_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_process_initial_out_bufs, "");
SYMBOL_FLAGS(venus_helper_process_initial_out_bufs, 0x01);
KSYMTAB_FUNC(venus_helper_vb2_start_streaming, "");
SYMBOL_FLAGS(venus_helper_vb2_start_streaming, 0x01);
KSYMTAB_FUNC(venus_helper_m2m_device_run, "");
SYMBOL_FLAGS(venus_helper_m2m_device_run, 0x01);
KSYMTAB_FUNC(venus_helper_m2m_job_abort, "");
SYMBOL_FLAGS(venus_helper_m2m_job_abort, 0x01);
KSYMTAB_FUNC(venus_helper_session_init, "");
SYMBOL_FLAGS(venus_helper_session_init, 0x01);
KSYMTAB_FUNC(venus_helper_init_instance, "");
SYMBOL_FLAGS(venus_helper_init_instance, 0x01);
KSYMTAB_FUNC(venus_helper_get_out_fmts, "");
SYMBOL_FLAGS(venus_helper_get_out_fmts, 0x01);
KSYMTAB_FUNC(venus_helper_check_format, "");
SYMBOL_FLAGS(venus_helper_check_format, 0x01);
KSYMTAB_FUNC(venus_helper_set_stride, "");
SYMBOL_FLAGS(venus_helper_set_stride, 0x01);
KSYMTAB_FUNC(venus_a6l_clear_boot_status, "");
SYMBOL_FLAGS(venus_a6l_clear_boot_status, 0x01);
KSYMTAB_FUNC(venus_a6l_report, "");
SYMBOL_FLAGS(venus_a6l_report, 0x01);
KSYMTAB_FUNC(venus_a6l_power_on_fresh, "");
SYMBOL_FLAGS(venus_a6l_power_on_fresh, 0x01);
KSYMTAB_FUNC(hfi_session_create, "");
SYMBOL_FLAGS(hfi_session_create, 0x01);
KSYMTAB_FUNC(hfi_session_init, "");
SYMBOL_FLAGS(hfi_session_init, 0x01);
KSYMTAB_FUNC(hfi_session_destroy, "");
SYMBOL_FLAGS(hfi_session_destroy, 0x01);
KSYMTAB_FUNC(hfi_session_deinit, "");
SYMBOL_FLAGS(hfi_session_deinit, 0x01);
KSYMTAB_FUNC(hfi_session_start, "");
SYMBOL_FLAGS(hfi_session_start, 0x01);
KSYMTAB_FUNC(hfi_session_stop, "");
SYMBOL_FLAGS(hfi_session_stop, 0x01);
KSYMTAB_FUNC(hfi_session_continue, "");
SYMBOL_FLAGS(hfi_session_continue, 0x01);
KSYMTAB_FUNC(hfi_session_abort, "");
SYMBOL_FLAGS(hfi_session_abort, 0x01);
KSYMTAB_FUNC(hfi_session_unload_res, "");
SYMBOL_FLAGS(hfi_session_unload_res, 0x01);
KSYMTAB_FUNC(hfi_session_flush, "");
SYMBOL_FLAGS(hfi_session_flush, 0x01);
KSYMTAB_FUNC(hfi_session_get_property, "");
SYMBOL_FLAGS(hfi_session_get_property, 0x01);
KSYMTAB_FUNC(hfi_session_set_property, "");
SYMBOL_FLAGS(hfi_session_set_property, 0x01);
KSYMTAB_FUNC(hfi_session_process_buf, "");
SYMBOL_FLAGS(hfi_session_process_buf, 0x01);

SYMBOL_CRC(venus_a6l_marks, 0xf599cbd9);
SYMBOL_CRC(venus_close_common, 0x4515a775);
SYMBOL_CRC(venus_helper_check_codec, 0x2e55741b);
SYMBOL_CRC(venus_helper_queue_dpb_bufs, 0xb1b057a3);
SYMBOL_CRC(venus_helper_free_dpb_bufs, 0xbf8b615a);
SYMBOL_CRC(venus_helper_alloc_dpb_bufs, 0x6e7ee249);
SYMBOL_CRC(venus_helper_intbufs_alloc, 0x44ce25ca);
SYMBOL_CRC(venus_helper_intbufs_free, 0x8af8054f);
SYMBOL_CRC(venus_helper_intbufs_realloc, 0x93a668a2);
SYMBOL_CRC(venus_helper_get_ts_metadata, 0xf1de3e59);
SYMBOL_CRC(venus_helper_unregister_bufs, 0x661b3ca7);
SYMBOL_CRC(venus_helper_get_bufreq, 0x52edafc9);
SYMBOL_CRC(venus_helper_get_profile_level, 0x16a3c1b7);
SYMBOL_CRC(venus_helper_set_profile_level, 0xafe5a642);
SYMBOL_CRC(venus_helper_get_framesz_raw, 0xb5da1da9);
SYMBOL_CRC(venus_helper_get_framesz, 0xd21da2e4);
SYMBOL_CRC(venus_helper_set_input_resolution, 0xd27030d5);
SYMBOL_CRC(venus_helper_set_output_resolution, 0xce18169a);
SYMBOL_CRC(venus_helper_set_work_mode, 0xc3250387);
SYMBOL_CRC(venus_helper_set_format_constraints, 0x2c925240);
SYMBOL_CRC(venus_helper_set_num_bufs, 0xafa87550);
SYMBOL_CRC(venus_helper_set_raw_format, 0xc99920d7);
SYMBOL_CRC(venus_helper_set_color_format, 0xc9eb87f7);
SYMBOL_CRC(venus_helper_set_multistream, 0xd97f2742);
SYMBOL_CRC(venus_helper_set_dyn_bufmode, 0xb271213d);
SYMBOL_CRC(venus_helper_set_bufsize, 0xa1a1c717);
SYMBOL_CRC(venus_helper_get_opb_size, 0xf29d2576);
SYMBOL_CRC(venus_helper_release_buf_ref, 0x0e658a3e);
SYMBOL_CRC(venus_helper_acquire_buf_ref, 0x74d5a23d);
SYMBOL_CRC(venus_helper_find_buf, 0xa1a18f3d);
SYMBOL_CRC(venus_helper_change_dpb_owner, 0x3872bbd3);
SYMBOL_CRC(venus_helper_vb2_buf_init, 0xeddeccdc);
SYMBOL_CRC(venus_helper_vb2_buf_prepare, 0x9c621ab4);
SYMBOL_CRC(venus_helper_vb2_buf_queue, 0x23e1ba01);
SYMBOL_CRC(venus_helper_buffers_done, 0x1b46a355);
SYMBOL_CRC(venus_helper_vb2_stop_streaming, 0x17a8add2);
SYMBOL_CRC(venus_helper_vb2_queue_error, 0x17270050);
SYMBOL_CRC(venus_helper_process_initial_cap_bufs, 0x138e102f);
SYMBOL_CRC(venus_helper_process_initial_out_bufs, 0x7ab98f7f);
SYMBOL_CRC(venus_helper_vb2_start_streaming, 0x92a17be6);
SYMBOL_CRC(venus_helper_m2m_device_run, 0x27b12c5f);
SYMBOL_CRC(venus_helper_m2m_job_abort, 0x2d693ecb);
SYMBOL_CRC(venus_helper_session_init, 0xa06be2af);
SYMBOL_CRC(venus_helper_init_instance, 0x51decbda);
SYMBOL_CRC(venus_helper_get_out_fmts, 0x5f3fb3fe);
SYMBOL_CRC(venus_helper_check_format, 0x78751772);
SYMBOL_CRC(venus_helper_set_stride, 0xe08dcc07);
SYMBOL_CRC(venus_a6l_clear_boot_status, 0x2b0aaadc);
SYMBOL_CRC(venus_a6l_report, 0x22ebe2e6);
SYMBOL_CRC(venus_a6l_power_on_fresh, 0xafaf4077);
SYMBOL_CRC(hfi_session_create, 0x2d7fa033);
SYMBOL_CRC(hfi_session_init, 0x93fc7e8a);
SYMBOL_CRC(hfi_session_destroy, 0x6b155fb0);
SYMBOL_CRC(hfi_session_deinit, 0x998fdb38);
SYMBOL_CRC(hfi_session_start, 0xbd0feb7a);
SYMBOL_CRC(hfi_session_stop, 0xd3c51e9c);
SYMBOL_CRC(hfi_session_continue, 0x2bad3a86);
SYMBOL_CRC(hfi_session_abort, 0x74d36370);
SYMBOL_CRC(hfi_session_unload_res, 0xa5c22875);
SYMBOL_CRC(hfi_session_flush, 0x2deedc92);
SYMBOL_CRC(hfi_session_get_property, 0xf85a7d0f);
SYMBOL_CRC(hfi_session_set_property, 0x3bda7731);
SYMBOL_CRC(hfi_session_process_buf, 0xe1df6e22);

static const struct modversion_info ____versions[]
__used __section("__versions") = {
	{ 0xe523ad75, "synchronize_irq" },
	{ 0x8d074ffb, "v4l2_m2m_ctx_release" },
	{ 0xc6fca5ad, "v4l2_m2m_release" },
	{ 0x5b64d859, "v4l2_fh_del" },
	{ 0x6b810beb, "v4l2_fh_exit" },
	{ 0x0a9a24c7, "v4l2_ctrl_handler_free" },
	{ 0x8257637c, "__platform_driver_register" },
	{ 0x341c5ac4, "platform_driver_unregister" },
	{ 0x124bad4d, "kstrtobool" },
	{ 0x7cc58672, "mutex_lock" },
	{ 0x590da41f, "mutex_unlock" },
	{ 0xdcc7acac, "__pm_runtime_resume" },
	{ 0xa65c6def, "alt_cb_patch_nops" },
	{ 0xe2d54f4a, "__pm_runtime_idle" },
	{ 0xa2aaa0e5, "_dev_info" },
	{ 0xf0fdf6cb, "__stack_chk_fail" },
	{ 0x1141206a, "devm_kmalloc" },
	{ 0x5fb26bb1, "devm_platform_ioremap_resource" },
	{ 0xefab1fe6, "devm_of_icc_get" },
	{ 0x513d9342, "platform_get_irq" },
	{ 0x1f2c242f, "of_device_get_match_data" },
	{ 0x5688a23f, "mutex_init_generic" },
	{ 0xffeedf6a, "delayed_work_timer_fn" },
	{ 0xf9ddb5d9, "timer_init_key" },
	{ 0xf04a02c2, "__init_waitqueue_head" },
	{ 0x6b09de2a, "devm_request_threaded_irq" },
	{ 0xe15b5bb1, "v4l2_device_register" },
	{ 0x16c49a3f, "pm_runtime_enable" },
	{ 0xdc7f089c, "__pm_runtime_disable" },
	{ 0xa1677155, "__pm_runtime_set_status" },
	{ 0x6f1df600, "v4l2_device_unregister" },
	{ 0x948f1413, "of_platform_populate" },
	{ 0x3267865f, "of_platform_depopulate" },
	{ 0x9fa7184a, "cancel_delayed_work_sync" },
	{ 0x84a8d0eb, "of_changeset_revert" },
	{ 0x05610897, "of_changeset_destroy" },
	{ 0x037a0cba, "kfree" },
	{ 0x87d4c3f3, "_dev_warn" },
	{ 0x3ce4ca6f, "disable_irq" },
	{ 0x0d6a5488, "dma_set_mask" },
	{ 0x632b948d, "dma_set_coherent_mask" },
	{ 0xf9a482f9, "msleep" },
	{ 0x4d924f20, "memremap" },
	{ 0x4a331da5, "vmalloc_noprof" },
	{ 0x4829a47e, "memcpy" },
	{ 0x9e9fdd9d, "memunmap" },
	{ 0x680afe84, "dev_coredumpv" },
	{ 0xc3055d20, "usleep_range_state" },
	{ 0xfcec0987, "enable_irq" },
	{ 0x27bbf221, "disable_irq_nosync" },
	{ 0x488c520e, "___ratelimit" },
	{ 0xb6c4379f, "system_percpu_wq" },
	{ 0xb2fcb56d, "queue_delayed_work_on" },
	{ 0xcead5019, "__wake_up" },
	{ 0x5cbb9ddd, "kmalloc_caches" },
	{ 0x350826cd, "__kmalloc_cache_noprof" },
	{ 0x696f2b63, "of_changeset_init" },
	{ 0x3c2b68f7, "of_changeset_apply" },
	{ 0x2f3d7593, "_dev_err" },
	{ 0x1ddcf932, "of_find_node_by_name" },
	{ 0x0f65e175, "of_node_put" },
	{ 0xa80992de, "of_changeset_create_node" },
	{ 0x0a2e804a, "of_changeset_add_prop_string" },
	{ 0x6b0c07ab, "icc_set_bw" },
	{ 0xb43f9365, "ktime_get" },
	{ 0xd1293ceb, "param_ops_int" },
	{ 0x5db6c765, "param_ops_bool" },
	{ 0xe9cfcf72, "param_get_bool" },
	{ 0xef75a9a1, "pm_runtime_force_suspend" },
	{ 0x94f023b9, "pm_runtime_force_resume" },
	{ 0xef25f70f, "__list_del_entry_valid_or_report" },
	{ 0x5bdd399a, "dma_free_attrs" },
	{ 0x77c3931e, "ida_free" },
	{ 0x00d05077, "dma_alloc_attrs" },
	{ 0x533237dc, "ida_alloc_range" },
	{ 0x04680260, "__list_add_valid_or_report" },
	{ 0xdcb764ad, "memset" },
	{ 0x92997ed8, "_printk" },
	{ 0xc5b6f236, "queue_work_on" },
	{ 0x1101fb5a, "v4l2_m2m_buf_remove_by_idx" },
	{ 0x5eb33962, "vb2_plane_cookie" },
	{ 0x0961f94a, "v4l2_m2m_buf_queue" },
	{ 0x87963d45, "v4l2_m2m_buf_remove_by_buf" },
	{ 0x66ee2b00, "vb2_buffer_done" },
	{ 0x4d93d368, "__dynamic_dev_dbg" },
	{ 0xb4e32191, "dump_stack" },
	{ 0x1799fbd5, "v4l2_m2m_buf_remove" },
	{ 0x4a1ef48e, "vb2_queue_error" },
	{ 0xa1c1db49, "v4l2_m2m_job_finish" },
	{ 0x9b128a66, "qcom_scm_set_remote_state" },
	{ 0x99094fb2, "qcom_scm_is_available" },
	{ 0xc32324bd, "of_property_read_string_helper" },
	{ 0xc90ae225, "of_reserved_mem_region_to_resource" },
	{ 0xd2a4cbac, "request_firmware" },
	{ 0xe8a3861c, "qcom_mdt_get_size" },
	{ 0x3557e0f9, "qcom_mdt_load" },
	{ 0x61cb6b08, "qcom_mdt_load_no_init" },
	{ 0xc6d09aa9, "release_firmware" },
	{ 0xdd7e3192, "qcom_scm_pas_auth_and_reset" },
	{ 0x8d4112df, "qcom_scm_mem_protect_video_var" },
	{ 0xfc52abc7, "qcom_scm_pas_shutdown" },
	{ 0x25b8e614, "iommu_map" },
	{ 0x05d86265, "iommu_unmap" },
	{ 0x9084c335, "of_get_child_by_name" },
	{ 0x09e94b27, "platform_device_register_full" },
	{ 0x3e159be8, "of_dma_configure_id" },
	{ 0x3899eaff, "iommu_paging_domain_alloc_flags" },
	{ 0xaf9a9e62, "iommu_attach_device" },
	{ 0x906e2ca0, "iommu_domain_free" },
	{ 0x85743a61, "platform_device_unregister" },
	{ 0x605c262b, "iommu_detach_device" },
	{ 0x56554b97, "__kmalloc_large_noprof" },
	{ 0x30c8bc8d, "__init_swait_queue_head" },
	{ 0xb35012b0, "wait_for_completion_timeout" },
	{ 0x2e29d1d8, "complete" },
	{ 0xa07a37f0, "memchr" },
	{ 0xbcab6ee6, "sscanf" },
	{ 0xeeffa750, "qcom_smem_get" },
	{ 0x0ed7ff7a, "__var_waitqueue" },
	{ 0x681549bc, "init_wait_var_entry" },
	{ 0xdb9c9937, "prepare_to_wait_event" },
	{ 0x01000e51, "schedule" },
	{ 0xcc1f2035, "finish_wait" },
	{ 0xf8f61ebc, "wake_up_var" },
	{ 0x9f46ced8, "__sw_hweight64" },
	{ 0x167c5967, "print_hex_dump" },
	{ 0x9699139b, "devm_pm_domain_attach_list" },
	{ 0xe5ff6eb3, "devm_clk_get" },
	{ 0x510b34c1, "devm_pm_opp_set_config" },
	{ 0x14db71c4, "dev_pm_genpd_set_hwmode" },
	{ 0xb6e6d99d, "clk_disable" },
	{ 0xb077e70a, "clk_unprepare" },
	{ 0x0412d674, "dev_pm_opp_find_freq_ceil" },
	{ 0x33672e0e, "dev_pm_opp_put" },
	{ 0x76d9b876, "clk_set_rate" },
	{ 0x7c9a7371, "clk_prepare" },
	{ 0x815588a6, "clk_enable" },
	{ 0x556e4390, "clk_get_rate" },
	{ 0xde17be82, "dev_pm_opp_set_rate" },
	{ 0x8b149c36, "clk_is_match" },
	{ 0xf7ed18ea, "devm_pm_opp_of_add_table" },
	{ 0x4fd19341, "dev_pm_opp_add_dynamic" },
	{ 0x6c4b6684, "reset_control_assert" },
	{ 0xb2210d64, "reset_control_deassert" },
	{ 0x455a45c8, "dev_pm_opp_find_freq_floor" },
	{ 0xd703fd8e, "__devm_reset_control_get" },
	{ 0xa4dffd7f, "of_device_is_compatible" },
	{ 0x3126a90a, "param_ops_ulong" },
	{ 0xa0e86660, "debugfs_create_dir" },
	{ 0xdc84cf7e, "debugfs_create_x32" },
	{ 0x59ddcdc7, "debugfs_remove" },
	{ 0x174c9140, "module_layout" },
};

MODULE_INFO(depends, "v4l2-mem2mem,videodev,videobuf2-common,mdt_loader");

MODULE_ALIAS("of:N*T*Cqcom,msm8916-venus");
MODULE_ALIAS("of:N*T*Cqcom,msm8916-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,msm8939-venus");
MODULE_ALIAS("of:N*T*Cqcom,msm8939-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,msm8996-venus");
MODULE_ALIAS("of:N*T*Cqcom,msm8996-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,msm8998-venus");
MODULE_ALIAS("of:N*T*Cqcom,msm8998-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,qcm2290-venus");
MODULE_ALIAS("of:N*T*Cqcom,qcm2290-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,sc7180-venus");
MODULE_ALIAS("of:N*T*Cqcom,sc7180-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,sdm660-venus");
MODULE_ALIAS("of:N*T*Cqcom,sdm660-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,sdm845-venus");
MODULE_ALIAS("of:N*T*Cqcom,sdm845-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,sdm845-venus-v2");
MODULE_ALIAS("of:N*T*Cqcom,sdm845-venus-v2C*");
MODULE_ALIAS("of:N*T*Cqcom,sc7280-venus");
MODULE_ALIAS("of:N*T*Cqcom,sc7280-venusC*");
MODULE_ALIAS("of:N*T*Cqcom,sm8250-venus");
MODULE_ALIAS("of:N*T*Cqcom,sm8250-venusC*");

MODULE_INFO(srcversion, "0EA40151AB5FF7F14DAC91C");
