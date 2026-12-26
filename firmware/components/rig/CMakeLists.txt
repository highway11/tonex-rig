idf_component_register(SRCS "rig_tone.c" "rig_window.c" "rig_song.c" "rig_beat.c" "rig_jam.c" "rig_ctl.c" "fx_names.c"
                       INCLUDE_DIRS "include" "openrig"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES openrig_link)
