SECTIONS
{
    . = 0x3d13930;
    .text : { *(.text) }
    PROVIDE(pilot_dlsym_plt = 0x15930e0);
    PROVIDE(pilot_dlopen_plt = 0x1592dd0);
    PROVIDE(pilot_resume = 0x1591cd0);
}
