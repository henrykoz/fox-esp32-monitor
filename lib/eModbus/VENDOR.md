Vendored from https://github.com/eModbus/eModbus tag v1.7.6.stable
(commit 0d9992ca01ea2b7f8fa181aa5672ade32997931a).

library.json was changed to drop the AsyncTCP and Ethernet dependencies, and to
exclude ModbusClientTCPasync.cpp and ModbusServerTCPasync.cpp from the build.
Those async sources remain in src/ if they are needed later.

License: MIT (see license.md).
