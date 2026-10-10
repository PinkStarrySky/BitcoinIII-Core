# Security Policy

## Supported Versions

New BitcoinIII-Core versions are provided as upstream Bitcoin Core versions are released, unless BC3-specific code requires important changes. Node operators should always update to the latest version of BitcoinIII-Core to ensure they benefit from the latest security patches.

## Reporting a Vulnerability

To report security issues, please send an email to bc3dev@proton.me.

The following key may be used to communicate sensitive information to BC3Dev:

| Name | Fingerprint |
|------|-------------|
| BC3Dev | 59E9 AF65 0394 E29E 74FF  7473 04BC 38AB BE9F A61D |

You can import a key by running the following command with that individual's fingerprint: `gpg --keyserver hkps://keys.openpgp.org --recv-keys "<fingerprint>"` Ensure that you put quotes around fingerprints containing spaces. BC3Dev's key can also be imported using `gpg --keyserver hkps://keys.openpgp.org --auto-key-locate keyserver --locate-keys bc3dev@proton.me` (but do verify the fingerprint).
