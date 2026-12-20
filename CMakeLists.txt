cmake_minimum_required(VERSION 3.20)
project(Vulkan_LYJ)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/packagePath.txt" OPTIONAL)
endif()
if(SLAM_LYJ_RECONSTRUCTION)
    include(Reconstruction.cmake)
    return()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Release")
endif()

# 借助 CMake 的 Release 预设（/O2 /Ob2）做优化；只有在明确需要单步调试 Release 时才关掉
option(VULKAN_LYJ_DISABLE_OPTIMIZATION "Build with /Od /Ob0 (very slow, only for debugging)" OFF)
# 逐阶段打印 ProjectorVK::project() 的耗时（每帧刷屏 + 强制刷新 stdout，默认关闭）
option(VULKAN_LYJ_PROJECTOR_PROFILE "Print per-stage timings of ProjectorVK::project()" OFF)

if(MSVC)
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG")
    add_link_options(/DEBUG) #生成调试信息（测试在visual studio中有效）
    if(VULKAN_LYJ_DISABLE_OPTIMIZATION)
        set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Od /Ob0")
    endif()
elseif(UNIX)
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -g")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -g")
endif()

set(${PROJECT_NAME}_LIBRARY_OUTPUT_PATH ${CMAKE_SOURCE_DIR}/Output)
set(${PROJECT_NAME}_CMAKE_FILE)
set(CMAKE_INSTALL_PREFIX ${CMAKE_SOURCE_DIR}/install)
option(TEST_TEXTURE_VULKAN "test texture" OFF)
option(TEST_ORB_MATCHER "test Vulkan ORB matching" OFF)
option(TEST_SIFT_MATCHER "test descriptor-only Vulkan SIFT matching" OFF)
option(VULKAN_LYJ_BUILD_EXAMPLES "Build Vulkan_LYJ example applications" ON)

#cmake
if(DEFINED ${PROJECT_NAME}_CMAKE_FILE)
    include(${${PROJECT_NAME}_CMAKE_FILE})
elseif(EXISTS ${CMAKE_CURRENT_LIST_DIR}/../cmake/FuncLyj.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/../cmake/FuncLyj.cmake)
else()
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/FuncLyj.cmake)
endif()

#load config
set(VULKAN_LYJ_HOME_PATH "${CMAKE_CURRENT_SOURCE_DIR}/")
#或者直接写.h文件？
file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/VulkanConfig.h.in
    "#pragma once\n#define VULKAN_LYJ_HOME_PATH \"@VULKAN_LYJ_HOME_PATH@\""
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/VulkanConfig.h.in
    ${CMAKE_CURRENT_SOURCE_DIR}/VulkanConfig.h
    @ONLY
)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/config)

set(${PROJECT_NAME}_BINARY_DIRS "${SLAM_LYJ_LEGACY_BIN_DIRS}")
#package
find_package(Vulkan REQUIRED)
# include_directories(${VULKAN_INCLUDE_DIRS})
#glfw
find_package(glfw3 CONFIG REQUIRED)
# include_directories(${GLFW_INCLUDE_DIRS})
#glm
find_package(glm CONFIG REQUIRED)
# include_directories(${GLM_INCLUDE_DIRS})

if(TEST_TEXTURE_VULKAN)
    find_package(libjpeg-turbo)
    list(APPEND ${PROJECT_NAME}_LIBRARIES libjpeg-turbo::turbojpeg)
    find_package(Eigen3)
    list(APPEND ${PROJECT_NAME}_INCLUDE_DIRS ${EIGEN3_INCLUDE_DIRS})
    #OpenCV
    find_package(OpenCV)
    # include_directories(${OpenCV_INCLUDE_DIRS})
    list(APPEND ${PROJECT_NAME}_BINARY_DIRS "${OpenCV_INSTALL_PATH}/bin;")
    find_package(flann)
    list(APPEND ${PROJECT_NAME}_INCLUDE_DIRS "${SLAM_LYJ_FLANN_INCLUDE}")
    list(APPEND ${PROJECT_NAME}_LIBRARIES flann::flann)
    if(TARGET COMMON_LYJ)
        list(APPEND ${PROJECT_NAME}_LIBRARIES COMMON_LYJ)
    else()
        find_package(COMMON_LYJ)
        list(APPEND ${PROJECT_NAME}_INCLUDE_DIRS ${COMMON_LYJ_DIR}/../../include)
        list(APPEND ${PROJECT_NAME}_LIBRARIES COMMON_LYJ::COMMON_LYJ)
        list(APPEND ${PROJECT_NAME}_BINARY_DIRS "${COMMON_LYJ_DIR}/../../bin\;")
        find_package(sqlite3)
        list(APPEND ${PROJECT_NAME}_BINARY_DIRS "${sqlite3_BINARY_DIR}\;")
    endif()
endif()

# The runtime loads the checked-in SPIR-V files beside their sources.
find_program(SHADERCOMPILER glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin")
if(Vulkan_GLSLANG_VALIDATOR_EXECUTABLE)
    set(SHADERCOMPILER "${Vulkan_GLSLANG_VALIDATOR_EXECUTABLE}")
endif()
file(GLOB_RECURSE VULKAN_LYJ_SHADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/shader/*.comp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${VULKAN_LYJ_SHADERS})
foreach(shader IN LISTS VULKAN_LYJ_SHADERS)
    if(SHADERCOMPILER AND "${shader}" IS_NEWER_THAN "${shader}.spv")
        execute_process(COMMAND "${SHADERCOMPILER}" -V "${shader}" -o "${shader}.spv"
            COMMAND_ERROR_IS_FATAL ANY)
    elseif(NOT EXISTS "${shader}.spv")
        message(FATAL_ERROR "Missing ${shader}.spv and glslangValidator")
    endif()
endforeach()

#project sources
set(VULKAN_LYJ_SRC_FILES)
GroupFiles(VULKAN_LYJ_SRC_FILES ${CMAKE_CURRENT_LIST_DIR} ".")
list(FILTER VULKAN_LYJ_SRC_FILES EXCLUDE REGEX "/CMakeFiles/")
add_library(${PROJECT_NAME} SHARED ${VULKAN_LYJ_SRC_FILES})

target_include_directories(${PROJECT_NAME} PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>
)

#dependencies headers and libraries
target_include_directories(${PROJECT_NAME} 
    PRIVATE ${VULKAN_INCLUDE_DIRS}
    PRIVATE ${GLFW_INCLUDE_DIRS}
    PRIVATE ${GLM_INCLUDE_DIRS}
)
        
# target_link_libraries(${PROJECT_NAME} ${VULKAN_LIBRARIES} glm::glm ${GLFW_LIBRARIES}  ${OpenCV_LIBS} )
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Vulkan glfw glm::glm ${CMAKE_DL_LIBS})

# VULKAN_LYJ_EXPORTS: 头文件据此在“构建库”时用 dllexport、被其它工程包含时用 dllimport
target_compile_definitions(${PROJECT_NAME} PRIVATE SLAM_LYJ_API_EXPORTS VULKAN_LYJ_EXPORTS)
if(VULKAN_LYJ_PROJECTOR_PROFILE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE VULKAN_LYJ_PROJECTOR_PROFILE)
endif()

#output
if(DEFINED ${PROJECT_NAME}_LIBRARY_OUTPUT_PATH)
    set_target_properties(${PROJECT_NAME} PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
    ARCHIVE_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
    RUNTIME_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
    )
endif()

# ################################example##################################
if(VULKAN_LYJ_BUILD_EXAMPLES)
enable_testing()
add_executable(${PROJECT_NAME}DepthSmoke example/DepthSmoke.cpp)
target_include_directories(${PROJECT_NAME}DepthSmoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME}DepthSmoke PRIVATE ${PROJECT_NAME} Vulkan::Vulkan glfw glm::glm)
add_test(NAME ${PROJECT_NAME}DepthSmoke COMMAND ${PROJECT_NAME}DepthSmoke)

if(DEFINED ${PROJECT_NAME}_LIBRARY_OUTPUT_PATH)
    set_target_properties(${PROJECT_NAME}DepthSmoke PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        ARCHIVE_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        RUNTIME_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
    )
endif()

if(TEST_ORB_MATCHER)
    add_executable(${PROJECT_NAME}ORBMatcherSmoke example/ORBMatcherSmoke.cpp)
    target_link_libraries(${PROJECT_NAME}ORBMatcherSmoke PRIVATE ${PROJECT_NAME} Vulkan::Vulkan glfw glm::glm)
    add_test(NAME ${PROJECT_NAME}ORBMatcherSmoke COMMAND ${PROJECT_NAME}ORBMatcherSmoke)

    if(DEFINED ${PROJECT_NAME}_LIBRARY_OUTPUT_PATH)
        set_target_properties(${PROJECT_NAME}ORBMatcherSmoke PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
            ARCHIVE_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
            RUNTIME_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        )
    endif()
endif()

if(TEST_SIFT_MATCHER)
    add_executable(${PROJECT_NAME}SIFTMatcherSmoke example/SIFTMatcherSmoke.cpp)
    target_link_libraries(${PROJECT_NAME}SIFTMatcherSmoke PRIVATE ${PROJECT_NAME} Vulkan::Vulkan glfw glm::glm)
    add_test(NAME ${PROJECT_NAME}SIFTMatcherSmoke COMMAND ${PROJECT_NAME}SIFTMatcherSmoke)

    if(DEFINED ${PROJECT_NAME}_LIBRARY_OUTPUT_PATH)
        set_target_properties(${PROJECT_NAME}SIFTMatcherSmoke PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
            ARCHIVE_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
            RUNTIME_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        )
    endif()
endif()

if(MSVC)
    set_target_properties(${PROJECT_NAME}DepthSmoke PROPERTIES VS_DEBUGGER_ENVIRONMENT "PATH=${${PROJECT_NAME}_BINARY_DIRS}")
endif()

add_executable(${PROJECT_NAME}Bin example/VulkanTest.cpp example/VulkanTest.h)
if(NOT TEST_TEXTURE_VULKAN)
    set_property(TARGET ${PROJECT_NAME}Bin PROPERTY EXCLUDE_FROM_ALL TRUE)
endif()
target_include_directories(${PROJECT_NAME}Bin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${VULKAN_INCLUDE_DIRS} ${GLFW_INCLUDE_DIRS} ${GLM_INCLUDE_DIRS} ${OpenCV_INCLUDE_DIRS} ${${PROJECT_NAME}_INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME}Bin PRIVATE ${PROJECT_NAME} ${OpenCV_LIBS} Vulkan::Vulkan glfw glm::glm ${${PROJECT_NAME}_LIBRARIES})

if(DEFINED ${PROJECT_NAME}_LIBRARY_OUTPUT_PATH)
    set_target_properties(${PROJECT_NAME}Bin PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        ARCHIVE_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
        RUNTIME_OUTPUT_DIRECTORY ${${PROJECT_NAME}_LIBRARY_OUTPUT_PATH}
    )
endif()

if(MSVC)
    set_target_properties(${PROJECT_NAME}Bin PROPERTIES VS_DEBUGGER_ENVIRONMENT "PATH=${${PROJECT_NAME}_BINARY_DIRS}")
endif()
endif()

# ################################install##################################
file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/Config.cmake.in
    "@PACKAGE_INIT@\ninclude(\"\${CMAKE_CURRENT_LIST_DIR}/${PROJECT_NAME}Targets.cmake\" )"
)

# 安装库和头文件
install(TARGETS ${PROJECT_NAME}
    EXPORT ${PROJECT_NAME}Targets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib # DLL 在 Windows 下会被安装到 bin/
    RUNTIME DESTINATION bin # 适用于 DLL 的运行时组件
    INCLUDES DESTINATION include
)

# #file
# install(FILES test.h
# DESTINATION include
# PERMISSIONS OWNER_READ GROUP_READ WORLD_READ)
# #directory
# install(DIRECTORY ./          # 注意末尾的斜杠
# DESTINATION include
# FILES_MATCHING PATTERN "*.h" # 仅匹配 .h 文件
# PERMISSIONS OWNER_READ GROUP_READ WORLD_READ
# )
# install(DIRECTORY ./
# DESTINATION include
# FILES_MATCHING
# PATTERN "*.h"            # 包含所有 .h 文件
# PATTERN "build/*"             # 匹配子目录名
# EXCLUDE                  # 排除该目录及其内容
# PATTERN "cmake/*"             # 匹配子目录名
# EXCLUDE                  # 排除该目录及其内容
# PATTERN "install/*"             # 匹配子目录名
# EXCLUDE                  # 排除该目录及其内容
# PATTERN "Lib/*"             # 匹配子目录名
# EXCLUDE                  # 排除该目录及其内容
# PERMISSIONS
# OWNER_READ GROUP_READ WORLD_READ
# )
install(DIRECTORY ./
    DESTINATION include
    FILES_MATCHING
    PATTERN "*.h" # 包含所有 .h 文件

    # 排除指定目录（递归匹配）
    PATTERN "build*" EXCLUDE # Exclude all local CMake build directories.
    PATTERN "cmake" EXCLUDE # 排除所有名为 cmake 的目录及内容
    PATTERN "install" EXCLUDE # 排除所有名为 install 的目录及内容
    PATTERN "Lib" EXCLUDE # 排除所有名为 Lib 的目录及内容
    PATTERN ".git" EXCLUDE # 排除所有名为 Lib 的目录及内容
    PATTERN ".vscode" EXCLUDE # 排除所有名为 Lib 的目录及内容
    PATTERN "example" EXCLUDE # 排除所有名为 Lib 的目录及内容
    PATTERN "Output" EXCLUDE # 排除所有名为 Lib 的目录及内容

    # 或使用正则表达式精确匹配路径（更严格）
    # PATTERN "/(build|cmake|install|Lib)(/.*)?$" EXCLUDE
    # 设置权限
    PERMISSIONS
    OWNER_READ GROUP_READ WORLD_READ
)

# 安装后删除空目录（可选）
install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/cleanup.cmake")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cleanup.cmake [[
file(GLOB VULKAN_LYJ_INSTALLED_BUILD_DIRS "${CMAKE_INSTALL_PREFIX}/include/build*")
file(REMOVE_RECURSE ${VULKAN_LYJ_INSTALLED_BUILD_DIRS})
file(REMOVE_RECURSE "${CMAKE_INSTALL_PREFIX}/include/cmake")
file(REMOVE_RECURSE "${CMAKE_INSTALL_PREFIX}/include/install")
file(REMOVE_RECURSE "${CMAKE_INSTALL_PREFIX}/include/Lib")
]])

# set(TARGETNAME ${PROJECT_NAME}Targets)
# 导出目标配置
install(EXPORT ${PROJECT_NAME}Targets
    FILE ${PROJECT_NAME}Targets.cmake
    NAMESPACE ${PROJECT_NAME}::
    DESTINATION lib/cmake
)

# 生成包配置文件
include(CMakePackageConfigHelpers)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/Config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}Config.cmake
    INSTALL_DESTINATION lib/cmake
)
write_basic_package_version_file(
    ${PROJECT_NAME}ConfigVersion.cmake
    VERSION 1.0.0
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}Config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}ConfigVersion.cmake
    DESTINATION lib/cmake
)
