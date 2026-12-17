# A2DP discovery host tests

This harness compiles the production `bt_discovery.cpp` with minimal GAP, timer,
and FreeRTOS stubs. From a Visual Studio x64 developer command prompt at the
repository root, build and run it in a temporary directory:

```bat
mkdir "%TEMP%\a2dp-discovery-native" 2>nul
pushd "%TEMP%\a2dp-discovery-native"
cl /std:c++17 /EHsc /DUSE_ESP32 /I"<repo>\tests\native\a2dp_discovery\stubs" /I"<repo>\components\a2dp_speaker" "<repo>\tests\native\a2dp_discovery\test.cpp" "<repo>\components\a2dp_speaker\bt_discovery.cpp" /Fe:discovery_test.exe
discovery_test.exe
popd
```

Replace `<repo>` with the absolute repository path. The stubs model the API,
not Bluetooth hardware or ESP-IDF task scheduling.
