# USB transport abstraction: WinUSB on Windows and libusb on Linux for the
# Qualcomm/MTK/SPRD/RK/Allwinner protocol implementations.
# Owner: protocols teammate.
#
# Contract: every protocol backend must only talk to an IUsbTransport, never to
# the OS directly. Implementations: WinUsbTransport / LibUsbTransport (hardware),
# MockTransport (unit tests).
add_library(gf_usb STATIC
    UsbTransport.cpp UsbTransport.h
    UsbIo.cpp UsbIo.h
    MockTransport.cpp MockTransport.h
    ProtocolSupport.cpp ProtocolSupport.h
    TaskReporter.cpp TaskReporter.h
    ToolOptions.cpp ToolOptions.h
    WinUsbTransport.cpp WinUsbTransport.h
    SerialTransport.cpp SerialTransport.h
    UsbSpeed.cpp UsbSpeed.h
)
target_include_directories(gf_usb PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(gf_usb PUBLIC gf_core Qt6::Core)
if(WIN32)
    target_link_libraries(gf_usb PRIVATE setupapi winusb)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
    target_sources(gf_usb PRIVATE LibUsbTransport.cpp LibUsbTransport.h)
    target_link_libraries(gf_usb PRIVATE PkgConfig::LIBUSB)
    target_compile_definitions(gf_usb PRIVATE GF_HAS_LIBUSB)
endif()
