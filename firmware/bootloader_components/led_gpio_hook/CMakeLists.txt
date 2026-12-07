idf_component_register(SRCS "hooks.c"
                        PRIV_INCLUDE_DIRS "../../components/led_indicator/include"
                        PRIV_REQUIRES hal)

# bootloader_before_init()/bootloader_after_init() are declared weak, so
# without this the linker would just drop this whole (otherwise unreferenced)
# static library from the bootloader link. Defining `bootloader_hooks_include`
# in hooks.c and forcing it in here is what makes the linker pull the rest of
# that file's symbols -- including the two hooks -- in with it.
