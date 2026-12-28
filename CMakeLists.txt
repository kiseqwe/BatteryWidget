cmake_minimum_required(VERSION 3.24)
project(BatteryWidget VERSION 1.5.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets DBus Svg OPTIONAL_COMPONENTS Test)
find_package(LayerShellQt REQUIRED)
find_package(KF6WindowSystem REQUIRED)

add_library(battery_core STATIC
    src/core/AppUpdater.h
    src/core/AppUpdater.cpp
    src/core/AutostartManager.h
    src/core/AutostartManager.cpp
    src/core/DeviceTypes.h
    src/core/ConfigStore.h
    src/core/ConfigStore.cpp
    src/core/DeviceManager.h
    src/core/DeviceManager.cpp
    src/core/DischargeCycleTracker.h
    src/core/DischargeCycleTracker.cpp
    src/core/ProfileRegistry.h
    src/core/ProfileRegistry.cpp
    src/core/ThemeEngine.h
    src/core/ThemeEngine.cpp
    src/core/LiquidGlassRenderer.h
    src/core/LiquidGlassRenderer.cpp
    src/core/UserProfileStore.h
    src/core/UserProfileStore.cpp
    src/core/ProfileAutoSwitcher.h
    src/core/ProfileAutoSwitcher.cpp
    src/core/WebHubLauncher.h
    src/core/WebHubLauncher.cpp
    src/providers/CompxProtocol.h
    src/providers/CompxProtocol.cpp
    src/providers/IDeviceProvider.h
    src/providers/IHidTransport.h
    src/providers/LinuxHidTransport.h
    src/providers/LinuxHidTransport.cpp
    src/providers/CompxHidProvider.h
    src/providers/CompxHidProvider.cpp
    src/providers/LogitechHidppProvider.h
    src/providers/LogitechHidppProvider.cpp
    src/providers/RazerHidProvider.h
    src/providers/RazerHidProvider.cpp
    src/providers/HyperXHidProvider.h
    src/providers/HyperXHidProvider.cpp
    src/providers/AuroraHidProvider.h
    src/providers/AuroraHidProvider.cpp
    src/providers/KeychronHidProvider.h
    src/providers/KeychronHidProvider.cpp
    src/providers/RongyuanHidProvider.h
    src/providers/RongyuanHidProvider.cpp
    src/providers/SteelSeriesHidProvider.h
    src/providers/SteelSeriesHidProvider.cpp
    src/providers/CorsairHidProvider.h
    src/providers/CorsairHidProvider.cpp
    src/providers/AsusRogHidProvider.h
    src/providers/AsusRogHidProvider.cpp
    src/providers/GloriousEndgameHidProvider.h
    src/providers/GloriousEndgameHidProvider.cpp
    src/providers/SonyHidProvider.h
    src/providers/SonyHidProvider.cpp
    src/providers/HidTemplateProvider.h
    src/providers/HidTemplateProvider.cpp
    src/providers/UPowerProvider.h
    src/providers/UPowerProvider.cpp
    src/providers/UsbWiredProvider.h
    src/providers/UsbWiredProvider.cpp
)
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE BW_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT BW_GIT_COMMIT)
    set(BW_GIT_COMMIT "dev")
endif()

target_include_directories(battery_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(battery_core PRIVATE
    BW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    BW_GIT_COMMIT="${BW_GIT_COMMIT}"
    BW_REPO_URL="https://github.com/kiseqwe/BatteryWidget.git"
)
target_link_libraries(battery_core PUBLIC Qt6::Core Qt6::Gui Qt6::DBus)
target_compile_options(battery_core PRIVATE -Wall -Wextra -Wpedantic)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests" AND Qt6Test_FOUND)
    enable_testing()

    function(bw_add_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE battery_core Qt6::Test)
        target_compile_definitions(${name} PRIVATE BW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    bw_add_test(test_compx_protocol tests/test_compx_protocol.cpp)
    bw_add_test(test_profile_registry tests/test_profile_registry.cpp)
    bw_add_test(test_cycle_tracker tests/test_cycle_tracker.cpp)
    bw_add_test(test_hid_providers tests/test_hid_providers.cpp)
    bw_add_test(test_brand_providers tests/test_brand_providers.cpp)
    bw_add_test(test_device_manager tests/test_device_manager.cpp)
    bw_add_test(test_web_hub_and_wired tests/test_web_hub_and_wired.cpp)
    bw_add_test(test_theme_engine tests/test_theme_engine.cpp)
    bw_add_test(test_app_updater tests/test_app_updater.cpp)
endif()

add_executable(battery-widget
    src/main.cpp
    src/ui/DesktopWidgetWindow.h
    src/ui/DesktopWidgetWindow.cpp
    src/ui/WidgetCanvasWindow.h
    src/ui/WidgetCanvasWindow.cpp
    src/ui/TrayController.h
    src/ui/TrayController.cpp
    src/ui/AddDeviceDialog.h
    src/ui/AddDeviceDialog.cpp
    resources/resources.qrc
)
target_link_libraries(battery-widget PRIVATE
    battery_core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Svg
    LayerShellQt::Interface
    KF6::WindowSystem
)
target_compile_options(battery-widget PRIVATE -Wall -Wextra -Wpedantic)

include(GNUInstallDirs)
set(BW_DESKTOP_EXEC "${CMAKE_CURRENT_BINARY_DIR}/battery-widget")
set(BW_DESKTOP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app/battery-widget-256.png")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/packaging/battery-widget.desktop.in
    ${CMAKE_CURRENT_BINARY_DIR}/battery-widget.desktop
    @ONLY
)
set(BW_DESKTOP_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/battery-widget")
set(BW_DESKTOP_ICON "${CMAKE_INSTALL_FULL_DATADIR}/icons/hicolor/256x256/apps/battery-widget.png")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/packaging/battery-widget.desktop.in
    ${CMAKE_CURRENT_BINARY_DIR}/battery-widget.install.desktop
    @ONLY
)

install(TARGETS battery-widget RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY profiles/ DESTINATION ${CMAKE_INSTALL_DATADIR}/battery-widget/profiles FILES_MATCHING PATTERN "*.json")
foreach(_sz 32 48 64 128 256 512)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app/battery-widget-${_sz}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_sz}x${_sz}/apps
            RENAME battery-widget.png)
endforeach()
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app/battery-widget.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME battery-widget.svg)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/battery-widget.install.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
        RENAME battery-widget.desktop)
