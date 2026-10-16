package android.security.keystore;

import android.app.ActivityThread;
import android.app.AppGlobals;
import android.os.Build;
import java.io.ByteArrayInputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.SignatureException;
import java.security.cert.CertificateEncodingException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.Random;

public class CompatTest {
    private static int assertions;
    private static void check(boolean b, String message) {
        if (!b) throw new AssertionError(message);
        assertions++;
    }
    private static void reset() {} // Policy intentionally has no per-process decision cache.
    private static int differences(byte[] a, byte[] b) {
        check(a.length == b.length, "DER length stable");
        int n = 0;
        for (int i=0;i<a.length;i++) if(a[i]!=b[i]) n++;
        return n;
    }
    private static final class Throwing extends DelegatingX509Certificate {
        Throwing(X509Certificate c) {super(c);}
        @Override public byte[] getEncoded() throws CertificateEncodingException {
            throw new CertificateEncodingException("expected fixture error");
        }
    }
    public static void main(String[] args) throws Exception {
        byte[] fixture=Files.readAllBytes(Path.of(args[0]));
        byte[] original=fixture.clone(), changed=A6lIdnAttestation.encodedCopy(fixture);
        check(differences(fixture,changed)==2,"only two fixture bytes change");
        for(int i=0;i<fixture.length;i++) if(fixture[i]!=changed[i]) {
            check((fixture[i]==0&&changed[i]==-1)||(fixture[i]==2&&changed[i]==0),"expected scalar values");
        }
        check(Arrays.equals(fixture,original),"input not mutated");
        check(A6lIdnAttestation.encodedCopy(changed)==changed,"already presented fields unchanged");
        for(int n=0;n<fixture.length;n++) {
            byte[] prefix=Arrays.copyOf(fixture,n);
            check(A6lIdnAttestation.encodedCopy(prefix)==prefix,"all truncated prefixes unchanged");
        }
        byte[] older=fixture.clone();
        for(int i=0;i+3<older.length;i++) if(older[i]==2&&older[i+1]==2&&older[i+2]==1&&older[i+3]==-12)older[i+3]=-112;
        check(A6lIdnAttestation.encodedCopy(older)==older,"unsupported version unchanged");
        for(int f=1;f<=3;f++) {
            byte[] b=Files.readAllBytes(Path.of(args[f]));
            check(A6lIdnAttestation.encodedCopy(b)==b,"duplicate-root and public-root inputs unchanged");
        }
        check(A6lIdnAttestation.encodedCopy(null)==null,"null unchanged");
        byte[] oversized=new byte[16385];check(A6lIdnAttestation.encodedCopy(oversized)==oversized,"size bound");
        Random rng=new Random(0xa61);
        for(int n=0;n<20000;n++) {
            byte[] fuzz=new byte[rng.nextInt(1024)];rng.nextBytes(fuzz);byte[] saved=fuzz.clone();
            A6lIdnAttestation.encodedCopy(fuzz);check(Arrays.equals(fuzz,saved),"malformed input never mutated");
        }
        byte[] signed=Files.readAllBytes(Path.of(args[4]));
        X509Certificate cert=(X509Certificate)CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(signed));
        cert.verify(cert.getPublicKey());cert.checkValidity();
        reset();Build.DEVICE="a6l";ActivityThread.name=null;
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"zygote/pre-bind scope excluded");
        ActivityThread.name="other.app";
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"other package excluded");
        ActivityThread.name="fr.laposte.idn";Build.DEVICE="other";
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"other device excluded");
        Build.DEVICE="a6l";AppGlobals.pm.allowed=false;reset();
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"wrong signer excluded");
        AppGlobals.pm.allowed=true;AppGlobals.pm.unavailable=true;reset();
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"provider failure preserves original");
        AppGlobals.pm.unavailable=false;
        X509Certificate wrapper=A6lIdnCertificateCompat.wrap(cert);
        check(wrapper!=cert,"eligible process wraps certificate after retry");
        check(AppGlobals.pm.signerWasExpected,"public app signer pin, not source stamp");
        byte[] encoded=wrapper.getEncoded();
        check(differences(signed,encoded)==2,"real signed leaf changes only two scalar bytes");
        check(Arrays.equals(cert.getEncoded(),signed),"original certificate remains unchanged");
        wrapper.verify(cert.getPublicKey());
        check(Arrays.equals(wrapper.getSignature(),cert.getSignature()),"original signature delegated");
        check(Arrays.equals(wrapper.getTBSCertificate(),cert.getTBSCertificate()),"original signed TBS delegated");
        check(wrapper.getPublicKey().equals(cert.getPublicKey()),"original public key delegated");
        check(A6lIdnCertificateCompat.wrap(wrapper)==wrapper,"no nested wrapper");
        X509Certificate reparsed=(X509Certificate)CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(encoded));
        boolean rejected=false;
        try {reparsed.verify(cert.getPublicKey());}catch(SignatureException expected){rejected=true;}
        check(rejected,"modified copy is NOT a genuinely signed attestation");
        boolean encodingError=false;
        try{A6lIdnCertificateCompat.wrap(new Throwing(cert)).getEncoded();}catch(CertificateEncodingException expected){encodingError=true;}
        check(encodingError,"original encoding exceptions preserved");
        var context=ActivityThread.app;
        check(A6lBootloaderCompatPolicy.setEnabled(context,"fr.laposte.idn",false),"explicit off stored");
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"fr.laposte.idn"),"off overrides default");
        check(Arrays.equals(wrapper.getEncoded(),signed),"existing wrapper stops changing bytes after off");
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"off excludes future wrappers");
        check(A6lBootloaderCompatPolicy.setEnabled(context,"fr.laposte.idn",true),"enable pins installed signer");
        check(A6lBootloaderCompatPolicy.isEnabled(context,"fr.laposte.idn"),"La Poste can be reenabled");
        ActivityThread.name="other.app";
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"other apps default off");
        check(A6lBootloaderCompatPolicy.setEnabled(context,"other.app",true),"other app opt in");
        check(A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"opt in effective");
        check(A6lIdnCertificateCompat.wrap(cert)!=cert,"opt in wraps unrelated app");
        var otherUser=new android.app.Application(10);
        check(!A6lBootloaderCompatPolicy.isEnabled(otherUser,"other.app"),"choice isolated by user");
        check(A6lBootloaderCompatPolicy.setEnabled(otherUser,"other.app",true),"other user own opt in");
        check(A6lBootloaderCompatPolicy.setEnabled(context,"other.app",false),"first user off");
        check(A6lBootloaderCompatPolicy.isEnabled(otherUser,"other.app"),"first user cannot change second choice");
        check(A6lBootloaderCompatPolicy.setEnabled(context,"other.app",true),"first user on again");
        AppGlobals.pm.rawSigner=new byte[]{4,5,6};
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"different installed signer excluded");
        AppGlobals.pm.rawSigner=new byte[]{1,2,3};
        android.content.ContentResolver.failRead=true;
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"read failure preserves genuine certificate");
        android.content.ContentResolver.failRead=false;
        check(A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"read failure retries successfully");
        android.content.ContentResolver.failWrite=true;
        check(!A6lBootloaderCompatPolicy.setEnabled(context,"other.app",false),"write failure reported");
        android.content.ContentResolver.failWrite=false;
        check(A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"write failure does not alter choice");
        android.provider.Settings.Secure.putString(context.getContentResolver(),"a6l_bootloader_compat_other.app","1:"+"g".repeat(64));
        check(!A6lBootloaderCompatPolicy.isEnabled(context,"other.app"),"invalid digest excluded");
        check(!A6lBootloaderCompatPolicy.setEnabled(context,"bad/key",true),"invalid package rejected");
        check(!A6lBootloaderCompatPolicy.isEnabled(null,"other.app"),"null context excluded");
        ActivityThread.app=null;
        check(A6lIdnCertificateCompat.wrap(cert)==cert,"pre-application initialization excluded");
        ActivityThread.app=context;
        System.out.println("COMPAT_TEST_PASS assertions="+assertions+" cases=DER_bounds_fuzz_scope_signer_delegation_signature_limit");
    }
}
