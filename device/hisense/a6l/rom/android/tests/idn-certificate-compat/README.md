# A6L La Poste certificate compatibility tests

Run after applying framework patch0007 and Settings patch0005 to the Android tree:

```sh
python3 device/hisense/a6l/rom/android/tests/idn-certificate-compat/test-compat.py
```

`A6L_ANDROID_TREE` overrides `/home/a6l/android/a6l-lineage24`. Requires Python
cryptography and the tree's existing JDK21; no network, phone, root or app data.
Tests compile the actual applied framework adapter, per-user policy, App info
controller and original Android DelegatingX509Certificate against small
host-only Android service stubs.

Fixtures are synthetic DER and the two **public** nonsecure reference roots from
AOSP hardware/interfaces/security/keymint/aidl/default/ta/attest.rs. No phone
certificate, identifiers, aliases, personal data or private keys are included.
The duplicate-RootOfTrust fixture uses the supported500 version so rejection
cannot accidentally be explained by an unsupported version. An ephemeral unit
test key is generated in RAM only to build a valid signed test leaf; only its
public certificate is temporarily saved, and the temporary workspace is removed.

Coverage includes20k malformed inputs, all truncated prefixes, duplicates/public
roots, device/package/signer isolation, zygote/pre-bind scope, transient provider
failure/retry, exact two-byte changes, input immutability, original key/signature
delegation and encoding exceptions. Reparsing the changed copy must correctly
fail signature verification: the adapter does not create genuine attestation.

The per-app policy tests cover the retained La Poste default, explicit off,
opt-in for another signer-bound package, live opt-out of an existing wrapper,
separate users, signer changes, and settings read/write failures. Controller
tests cover null initialization, correct app/user stopping, administrative
restrictions, write failures, rollback after stop failure, and core/instant-app
exclusion. The switch does not extend the supported certificate format or
provide Play Integrity/server-side attestation.

Host tests do not establish real-app compatibility. Validate original signed
La Poste launch and persisted login across app restarts and phone reboot, with
the old diagnostic module absent. See docs/idn-persistent-workaround-20261015.md.
