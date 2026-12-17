# Device registry native tests

These tests use an in-memory mock of ESPHome Preferences. From a Visual Studio developer command prompt at the repository root, run:

```bat
cl /std:c++17 /EHsc /I tests\native\a2dp_registry /I components\a2dp_speaker tests\native\a2dp_registry\test_device_registry.cpp components\a2dp_speaker\device_registry.cpp /Fe:device_registry_test.exe
device_registry_test.exe
```
