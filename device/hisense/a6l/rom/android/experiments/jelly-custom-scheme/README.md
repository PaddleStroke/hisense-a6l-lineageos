# Prepared Jelly redirect fix

This patch consumes an app-only redirect after delivering it to its registered
handler, instead of also letting WebView show `ERR_UNKNOWN_URL_SCHEME`.

It passed a forward application check but has **not been built or installed**.
Keep it outside `android/patches`: the ROM pipeline applies every patch under
that directory automatically. The working La Poste activation does not depend
on this proposed browser change.

Before use, check the patch against `packages/apps/Jelly`, build/test both normal
web navigation and custom-scheme redirects, then promote it to the maintained
patch directory. The adjacent checksum pins the prepared patch.
