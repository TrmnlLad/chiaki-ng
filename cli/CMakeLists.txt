
find_package(SDL2 REQUIRED)
find_package(CURL REQUIRED)

add_executable(chiaki-ctl
		src/main.c
		src/compat.c
		src/compat.h
		src/config.c
		src/config.h
		src/psn.c
		src/psn.h
		src/hosts.c
		src/hosts.h
		src/pad.c
		src/pad.h
		src/play.c
		src/play.h)

target_link_libraries(chiaki-ctl chiaki-lib SDL2::SDL2 CURL::libcurl)
# glibc keeps lround & co. in a separate libm that must be linked explicitly
find_library(MATH_LIBRARY m)
if(MATH_LIBRARY)
	target_link_libraries(chiaki-ctl ${MATH_LIBRARY})
endif()
if(WIN32)
	# sdl2-compat's pkg-config file adds -mwindows; a GUI-subsystem exe is detached from
	# the console that started it, so it prints nothing and never reads stdin
	if(TARGET PkgConfig::PC_SDL2)
		get_target_property(_sdl2_link_opts PkgConfig::PC_SDL2 INTERFACE_LINK_OPTIONS)
		if(_sdl2_link_opts)
			list(REMOVE_ITEM _sdl2_link_opts -mwindows)
			set_target_properties(PkgConfig::PC_SDL2 PROPERTIES INTERFACE_LINK_OPTIONS "${_sdl2_link_opts}")
		endif()
	endif()
	target_link_libraries(chiaki-ctl shell32 ws2_32)
	# console app with our own main(); SDL must not swap in SDL_main/WinMain
	target_compile_definitions(chiaki-ctl PRIVATE SDL_MAIN_HANDLED)
endif()
if(CMAKE_C_COMPILER_ID STREQUAL GNU OR CMAKE_C_COMPILER_ID MATCHES Clang)
	target_compile_options(chiaki-ctl PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
install(TARGETS chiaki-ctl)
