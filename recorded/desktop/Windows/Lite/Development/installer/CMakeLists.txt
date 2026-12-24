# Install and maintain only the authenticated recording pack. The desktop
# editor and this helper use the same native catalogue and ZIP parser.
find_package(Qt6 6.9 REQUIRED COMPONENTS Core)
find_package(ZLIB REQUIRED)
qt_add_executable(dmspeaks_game WIN32 game.cpp ../companion/library.cpp)

target_compile_features(dmspeaks_game PRIVATE cxx_std_20)
target_link_libraries(dmspeaks_game PRIVATE Qt6::Core ZLIB::ZLIB)
if(WIN32)
    install(TARGETS dmspeaks_game RUNTIME DESTINATION bin)
endif()
