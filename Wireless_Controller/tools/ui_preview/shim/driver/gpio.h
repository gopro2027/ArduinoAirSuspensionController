// The host UI preview has no GPIO peripheral. PWR_Key.h includes this header for the driver's
// types, but the power code reaches the pin through the device_lib_exports power_* helpers, which
// host_services.cpp answers -- so nothing here is ever called.
#pragma once
