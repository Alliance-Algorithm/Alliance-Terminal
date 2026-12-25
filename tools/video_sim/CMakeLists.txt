add_executable(video_sim main.cpp)
set_target_properties(video_sim PROPERTIES OUTPUT_NAME video-sim)
target_compile_features(video_sim PRIVATE cxx_std_20)
target_link_libraries(
    video_sim
    PRIVATE terminal_options
            terminal_core
            terminal_video
            PkgConfig::FFMPEG_MEDIA
)
