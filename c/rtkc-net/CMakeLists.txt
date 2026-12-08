# Construction CMake du cœur réseau (C23). Aucune bibliothèque externe :
# c_port (../../c_port) est compilé ici, libc et libm pour le calcul,
# pthread pour la frontière gnss_net.h.
#   cmake -S c/rtkc-net -B build-cmake -DCMAKE_C_COMPILER=gcc-14
#   cmake --build build-cmake -j4
cmake_minimum_required(VERSION 3.21)
project(rtkc-net C)

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2")

set(CPORT "${CMAKE_CURRENT_SOURCE_DIR}/../../c_port")
set(AVERT -Wall -Wextra -Wpedantic -Werror -ffp-contract=off)

file(GLOB CODEC_SRC CONFIGURE_DEPENDS "${CPORT}/src/*.c")
file(GLOB ENGINE_SRC CONFIGURE_DEPENDS "${CPORT}/engine/src/*.c")
add_library(gnss_codec STATIC ${CODEC_SRC})
add_library(gnss_engine STATIC ${ENGINE_SRC})
foreach(lib gnss_codec gnss_engine)
    target_include_directories(${lib} PUBLIC "${CPORT}/include")
    target_compile_options(${lib} PRIVATE ${AVERT})
endforeach()
target_link_libraries(gnss_engine PUBLIC gnss_codec m)

find_package(Threads REQUIRED)
add_library(mnet STATIC src/reseau.c src/gnss_net.c)
target_include_directories(mnet PUBLIC include src)
target_compile_options(mnet PRIVATE ${AVERT})
target_link_libraries(mnet PUBLIC gnss_engine m Threads::Threads)

foreach(prog mnet-etat mnet-vidage test-suite)
    add_executable(${prog} src/${prog}.c)
    target_compile_options(${prog} PRIVATE ${AVERT})
    target_link_libraries(${prog} PRIVATE mnet)
endforeach()

# gnss-net du hub (crates/hub/src/bin/gnss_net.rs) et ses essais : en-têtes internes de c_port.
add_executable(mnet-gnss-net src/mnet-gnss-net.c src/gnet_serde.c)
add_executable(test-gnss-net src/test-gnss-net.c src/mnet-gnss-net.c src/gnet_serde.c)
target_compile_definitions(test-gnss-net PRIVATE GNET_NO_MAIN)
foreach(prog mnet-gnss-net test-gnss-net)
    target_include_directories(${prog} PRIVATE src "${CPORT}/engine/src")
    target_compile_options(${prog} PRIVATE ${AVERT})
    target_link_libraries(${prog} PRIVATE gnss_engine m)
endforeach()
