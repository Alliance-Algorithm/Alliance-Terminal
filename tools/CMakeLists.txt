add_subdirectory(rmcs_sim)
add_subdirectory(referee_sim)
add_subdirectory(ipc_probe)

if(TERMINAL_BUILD_FRONTEND)
    add_subdirectory(gui_smoke)
endif()
