add_executable(record_dump main.cpp)
set_target_properties(record_dump PROPERTIES OUTPUT_NAME record-dump)
target_compile_features(record_dump PRIVATE cxx_std_20)
target_link_libraries(
    record_dump
    PRIVATE terminal_options
            terminal_core
            terminal_record
            terminal_proto
)
