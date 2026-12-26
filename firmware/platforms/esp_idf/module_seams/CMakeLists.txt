# The module hardware seams alone, header-only (README.md): the motor and
# servo driver seams, the aux reset-line seam, the pin drive call and the core_os types they use,
# without the modules (whose components require DriveLink's core). The
# module_adapters_idf backends and the S3 aux (aux_controller/runtime) build
# against these.
set(components_dir "${CMAKE_CURRENT_LIST_DIR}/../../../components")
idf_component_register(
    INCLUDE_DIRS "${components_dir}/mod_motor/include"
                 "${components_dir}/mod_servo/include"
                 "${components_dir}/mod_aux_link/include"
                 "${components_dir}/pin_drive/include"
                 "${components_dir}/core_os/include"
                 "${components_dir}/os_base/include"
    REQUIRES hwcaps
)
