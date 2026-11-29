# BitcoinIII identity

The installed programs use the `bitcoinIII` prefix, including `bitcoinIIId`.
The wrapper `bitcoinIII node`, `bitcoinIII rpc`, and `bitcoinIII gui` invokes the
corresponding BitcoinIII binaries, including multiprocess binaries when selected.
Internal CMake targets and source filenames keep their upstream names, so
`cmake --build build --target bitcoind` builds `build/bin/bitcoinIIId`.
Developer test and benchmark programs remain `test_bitcoin` and `bench_bitcoin`.

The default configuration is `bitcoinIII.conf`. Default data directories are
`~/.bitcoinIII` on Unix, `~/Library/Application Support/BitcoinIII` on macOS,
and `%LOCALAPPDATA%\BitcoinIII` on Windows. An existing Windows
`%APPDATA%\BitcoinIII` directory continues to take precedence.
Explicit `-datadir` and `-conf` options remain available.

The GUI uses separate BitcoinIII settings, startup entries, application names,
and the established BitcoinIII artwork. Payment links use `bitcoinIII:`; URI
scheme comparisons are case insensitive. Amounts use `BC3`, `mBC3`, `uBC3`,
and `sat3`. The unit value and transaction serialization are unchanged.

Signed messages use the established `BitcoinIII Signed Message:\n` domain.
Bitcoin-domain signatures do not verify as BitcoinIII signatures. The v2 peer
transport retains the established `bitcoinIII_v2_shared_secret` salt plus the
network magic, so it remains compatible with existing BitcoinIII peers.
BIP32 domain strings, descriptor formats, and transaction encodings retain
their original values; product renaming must not change those protocols.

Copyright notices retain Bitcoin Core attribution. Historical release notes,
upstream URLs and issue references, dependency names, internal symbols, and
translation context identifiers are not renamed. This keeps provenance and
upstream merge paths intact without exposing Bitcoin names as installed node
identity.
