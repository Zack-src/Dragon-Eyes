add_library(dragon_eyes_example_plugin MODULE example_plugin.cpp)
target_link_libraries(dragon_eyes_example_plugin PRIVATE dragon_eyes_api dragon_eyes_options)
# MODULE suit LIBRARY_OUTPUT_DIRECTORY, y compris sous Windows.
set_target_properties(dragon_eyes_example_plugin PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY
                                                                     "${CMAKE_BINARY_DIR}/examples")
