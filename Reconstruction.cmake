set(VULKAN_LYJ_HOME_PATH "${CMAKE_CURRENT_SOURCE_DIR}/")
configure_file(VulkanConfig.h.in VulkanConfig.h @ONLY)
slam_shared_library(Vulkan_LYJ
    VulkanBuffer.cpp VulkanCommand.cpp VulkanCommon.cpp VulkanImplement.cpp
    VulkanInclude.cpp VulkanORBMatcher.cpp VulkanPipeline.cpp VulkanSIFTMatcher.cpp
    VulkanSwapChain.cpp projector/ProjectorVK.cpp)
target_include_directories(Vulkan_LYJ BEFORE PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>")
target_compile_definitions(Vulkan_LYJ PRIVATE VULKAN_LYJ_EXPORTS NOMINMAX)
set_target_properties(Vulkan_LYJ PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS OFF)
if(SLAM_LYJ_VULKAN_GLFW_TARGET)
    set(_vulkan_glfw_target "${SLAM_LYJ_VULKAN_GLFW_TARGET}")
else()
    set(_vulkan_glfw_target "${SLAM_LYJ_VULKAN_GLFW_LIBRARY}")
endif()
target_link_libraries(Vulkan_LYJ PRIVATE Vulkan::Vulkan ${CMAKE_DL_LIBS} ${_vulkan_glfw_target})
if(SLAM_LYJ_VULKAN_GLM_TARGET)
    target_link_libraries(Vulkan_LYJ PRIVATE ${SLAM_LYJ_VULKAN_GLM_TARGET})
endif()
set(_vulkan_include_dirs)
if(SLAM_LYJ_VULKAN_GLFW_INCLUDE_DIR)
    list(APPEND _vulkan_include_dirs "${SLAM_LYJ_VULKAN_GLFW_INCLUDE_DIR}")
endif()
if(SLAM_LYJ_VULKAN_GLM_INCLUDE_DIR)
    list(APPEND _vulkan_include_dirs "${SLAM_LYJ_VULKAN_GLM_INCLUDE_DIR}")
endif()
if(_vulkan_include_dirs)
    target_include_directories(Vulkan_LYJ PRIVATE ${_vulkan_include_dirs})
endif()

file(GLOB vulkan_headers RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "*.h")
list(REMOVE_ITEM vulkan_headers VulkanConfig.h)
slam_headers(Vulkan_LYJ ${vulkan_headers} projector "${CMAKE_CURRENT_BINARY_DIR}/VulkanConfig.h")

set(shader_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/shader")
file(GLOB_RECURSE shaders CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/shader"
    "shader/*.vert" "shader/*.frag" "shader/*.comp")
foreach(shader IN LISTS shaders)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/shader/${shader}")
    set(binary "${shader_dir}/${shader}.spv")
    get_filename_component(folder "${binary}" DIRECTORY)
    if(Vulkan_GLSLANG_VALIDATOR_EXECUTABLE)
        add_custom_command(OUTPUT "${binary}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
            COMMAND "${Vulkan_GLSLANG_VALIDATOR_EXECUTABLE}" -V "${source}" -o "${binary}"
            DEPENDS "${source}" VERBATIM)
    else()
        add_custom_command(OUTPUT "${binary}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}.spv" "${binary}"
            DEPENDS "${source}.spv" VERBATIM)
    endif()
    list(APPEND shader_binaries "${binary}")
endforeach()
add_custom_target(vulkan_shaders DEPENDS ${shader_binaries})
add_dependencies(Vulkan_LYJ vulkan_shaders)
install(DIRECTORY "${shader_dir}" DESTINATION bin)
