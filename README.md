BitcoinIII Core
===============

BitcoinIII Core is a full node and wallet for BitcoinIII (BC3), based on Bitcoin
Core v31.1 with its upstream history preserved. This source tree includes the
BC3Hash proof-of-work and aserti3-2d difficulty transition at mainnet height 64,400.

Project: https://Bitcoin-III.org/

Source and issue tracker: https://github.com/PinkStarrySky/BitcoinIII-Core

What is BitcoinIII Core?
---------------------

BitcoinIII Core connects to the BitcoinIII peer-to-peer network to download and fully
validate blocks and transactions. It also includes a wallet and graphical user
interface, which can be optionally built.

Further information is available in the [BC3 fork specification](doc/bc3-fork.md)
and [platform build instructions](doc/).

Installed executables use the `bitcoinIII` prefix: `bitcoinIIId`,
`bitcoinIII-cli`, `bitcoinIII-wallet`, `bitcoinIII-tx`, `bitcoinIII-util`,
and optional GUI and multiprocess programs. The `bitcoinIII` wrapper can
start the node, wallet, or GUI and call RPC methods.
The configuration file is `bitcoinIII.conf`; the default Unix data directory
is `~/.bitcoinIII`. Amounts use BC3 and fee rates use sat3/vB.
See [the branding notes](doc/bitcoinIII-branding.md) for retained upstream
source names and protocol identifiers.

License
-------

BitcoinIII Core is released under the terms of the MIT license. Original Bitcoin
Core attribution is preserved. See [COPYING](COPYING) for more
information or see https://opensource.org/license/MIT.

Development Process
-------------------

This development tree preserves the Bitcoin Core v31.1 history. Build and test
results apply only to configurations actually exercised. The inherited release
notes, upstream issue links, and dependency documentation retain their original
project references as provenance.

The contribution workflow is described in [CONTRIBUTING.md](CONTRIBUTING.md)
and useful hints for developers can be found in [doc/developer-notes.md](doc/developer-notes.md).

Testing
-------

Testing and code review is the bottleneck for development; we get more pull
requests than we can review and test on short notice. Please be patient and help out by testing
other people's pull requests, and remember this is a security-critical project where any mistake might cost people
lots of money.

### Automated Testing

Developers are strongly encouraged to write [unit tests](src/test/README.md) for new code, and to
submit new unit tests for old code. Unit tests can be compiled and run
(assuming they weren't disabled during the generation of the build system) with: `ctest`. Further details on running
and extending unit tests can be found in [/src/test/README.md](/src/test/README.md).

There are also [regression and integration tests](/test), written
in Python.
These tests can be run (if the [test dependencies](/test) are installed) with: `build/test/functional/test_runner.py`
(assuming `build` is your build directory).

The inherited CI configurations cover Windows, Linux, and macOS. Their presence
does not establish BitcoinIII platform coverage or activation readiness.

### Manual Quality Assurance (QA) Testing

Changes should be tested by somebody other than the developer who wrote the
code. This is especially important for large or high-risk changes. It is useful
to add a test plan to the pull request description if testing the changes is
not straightforward.

Translations
------------

Translations retain upstream context names with BitcoinIII product text.
Upstream translation imports need review to preserve the BitcoinIII identity.
