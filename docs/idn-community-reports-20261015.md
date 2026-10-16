# La Poste root/attestation community reports — checked 15 October 2026

No Magisk/module stack was installed as part of this research. Current spare
still has read-only diagnostic vendorff1adb9b and no app-accessible root.

## Previous A6L experiments are not a complete bootloader-hide test

- Global orange-to-green boot parameter broke stored PIN-key decryption; reverted
  before La Poste could be tested. Never repeat that candidate.
- App-only software property presentation generated zero actual substitution
  markers. Original SDK still failed, but the input was unexercised: inconclusive.
- Actual SDK leaf now observed: RootOfTrust deviceLocked=false/boot state2.
  Merely changing an Android property does not show that this certificate input
  has changed. Certificate-level comparison has only run with fixtures so far.

## Dated anecdotes, not compatibility guarantees

- Reddit,5 April2024: a commenter specifically reports La Poste L'Identite
  Numerique working with DenyList and Universal SafetyNet Fix. The parent topic
  is France Identite, a different application, so distinguish each comment.
  https://www.reddit.com/r/france/comments/1bw424f/france_identit%C3%A9_refuse_les_t%C3%A9l%C3%A9phone_root%C3%A9s/
- Reddit,13 June2025: detailed success claim for France Identite on rooted
  Pixel7Pro/Android15 with PIF/TrickyStore/addon. Relevant to the mechanism,
  NOT a success report for La Poste3.3 on our Android17 port.
  https://www.reddit.com/r/france/comments/1labs22/
- /e/OS forum,17 July2025: FP6 user says APatch+PlayIntegrityFix yields basic
  or sometimes no verdict, but Identite Numerique works. Self-report; no exact
  app version or evidence that the same protection path matches ours.
  https://community.e.foundation/t/fairphone-6-with-official-build-does-not-pass-integrity-checks/71772
- /e/OS,2 June2025: GalaxyS7/eOS2.9 La Poste activation report concerns installer
  provenance and browser cookies; this is another failure class, not proof of
  an attestation bypass. Current A6L failure is native SDK integrity termination.
  https://community.e.foundation/t/identite-numerique-france/46813

Targeted Reddit/general searches did not identify a reproducible2026 success
for La Poste3.3 on Android17. This is a search limitation, not proof none exists.
Do not conflate France Identite with La Poste, startup with full activation,
PlayProtect registration with device certification, or old SafetyNet with current
PlayIntegrity. Do not clear Google/app data or downgrade based on old recipes.

## Maintainers' own descriptions

- Magisk supplies root/module infrastructure and Zygisk process injection;
  installing it would add root capability to our current non-root user ROM.
  https://github.com/topjohnwu/Magisk
- PlayIntegrityFork targets Google PlayServices DroidGuard/PlayIntegrity behavior;
  its README distinguishes legacy Android<13 and newer verdicts. This alone
  does not establish it changes the direct Thales certificate check we captured.
  https://github.com/osm0sis/PlayIntegrityFork
- TrickyStore explicitly modifies Android key-attestation certificate chains,
  with per-package targeting. This layer matches the input we now know the SDK
  consumes. It is not evidence the module works on our custom Android17 port.
  https://github.com/5ec1cff/TrickyStore
- The current BootloaderSpoofer repository description scopes it to local
  attestation and says secure-backend certificate verification is a limitation.
  Do not infer that passing a local check completes server-side activation.
  https://github.com/Xposed-Modules-Repo/com.takattowo.bootloaderspoofer

The certificate-level hiding approach has NOT been ruled out. Use the prepared
finite input comparison to establish causality, then assess an established
module's compatibility before changing the non-root ROM into a module stack.
No general root installation or backend keybox material was obtained/tested.
