# La Poste Keystore capture — 15 October 2026

Capture `idn-jni-trace-20261015T054233Z` in
`firmware/extracted/idn-keystore-results-20261014-v2/laptop-evidence`.
The expired observer was rearmed by one ordinary reboot, with no flash.
Boot `133608ea-1aea-4d13-bd42-a988c2546c14`; same installed vendorb27f27c2,
original system/boot/APK, orange/user/release/API37/Enforcing verified.
Original stayawake15 restored; actual Android RUNNING_UNLOCKED and keyguard
showing=false observed before exactly one launch.

## Actual outcomes

All69 ART sites registered;10 metadata records,49 call records,7 IDs resolved,
zero overflow/errors; every recorded return completed with flags0. Automatic
observer cleanup completed. No app/API/SDK result or boot property modified.

- The SDK constructs public literal AndroidKeyStore just before getInstance;
  literal construction alone does not establish the actual method argument.
- getInstance returns nonnull, then load returns; following exception checks0.
- containsAlias returns true; alias contents were not exported.
- getCertificateChain returns nonnull and its observed length is3 (twice).
- getEncoded returns nonnull; following exception check0.
- Three getPublicKey calls return nonnull.
- Three verify(PublicKey) calls return, each immediately followed on the same
  thread by ExceptionCheck=false. This supports successful Java-level signature
  verification for these calls; it is not proof of a trusted attestation root.
- All28 observed ExceptionCheck calls report false. No pending exception or
  missing JNI method was observed in this scoped SDK call sequence.

Genuine query3 returns0 with encoded lower37/upper64/status36, a failure under
its Java contract. These numbers are randomized encoded values, not reason codes.
Original main PID4058 dies by10seconds at native182ca0/182c5c/17eddc/17f99c.
PID5315 at90seconds is a replacement process, not original-launch survival.
Phone remains in the same boot. No activation/server acceptance tested.

## What this narrows down

This is not an observed failure to resolve these methods, load the keystore,
find the SDK alias, obtain this chain, or complete these three signature checks.
The aggregate integrity check still rejects the device. A certificate being
internally self-consistent does not imply its issuer/root is trusted by the SDK.
The independent shell-key software/test-root/unlocked certificate evidence is
still not evidence of the SDK's own certificate contents or exact rejection.
Instrumentation may itself be detectable, and other native checks remain possible.

Static follow-up identifies the actual encoded-byte path:
SDK68b69c calls getEncoded, returns68b6a0, checks exceptions at68b620.
At682b18 it calls JNI GetArrayLength on that encoded array (return682b1c),
then GetByteArrayElements at682b34 (return682b38) and branches68eca8 if nonnull.
Chain GetObjectArrayElement returns at68cd4c (index fromw19) and68cbdc
(index fromw20). These are concrete next tracing sites to identify which chain
certificate is encoded and which native validation rejects it, without exporting
aliases, key material, account data or arbitrary Java strings. No new tracing
image has been prepared or installed yet; the current observer is one-shot and
now disarmed. Do not repeat a blind launch or mislabel certificate-root trust
as proven. Existing raw capture retained; interpretation.json contains safe metadata.
