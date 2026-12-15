// SPDX-License-Identifier: Apache-2.0
// Fenced capture (5.2 step B): the Java encoder of the system side (A6lEinkCaptureProtocol, taken out of frameworks/base
// patch 0011 by run-host-tests.sh) against the C one (test_fcap.c): "vectors" prints the same 200 messages in hex as
// "t_fcap vectors"; "decode FILE" reads such a file, decodes every line and encodes it again.
import com.android.server.display.A6lEinkCaptureProtocol;
import com.android.server.display.A6lEinkCaptureProtocol.Msg;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.List;

public final class FcapProtocolCheck {
    private static int sSeed = 20261211;

    private static int rnd() {
        sSeed = sSeed * 1664525 + 1013904223;
        return sSeed;
    }

    private static long rnd64() {
        long hi = rnd();
        long lo = rnd() & 0xffffffffL;
        return hi << 32 | lo;
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) s.append(String.format("%02x", x & 0xff));
        return s.toString();
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 1 && args[0].equals("vectors")) {
            for (int i = 0; i < 200; i++) {
                Msg m = new Msg(1 + (int) (((rnd() & 0xffffffffL) >>> 8) % 7));
                m.seq = rnd();
                m.flags = rnd();
                m.width = rnd();
                m.height = rnd();
                m.stride = rnd();
                m.format = rnd();
                m.rotation = rnd();
                m.size = rnd();
                m.tQueueNs = rnd64();
                m.tFenceNs = rnd64();
                m.tSendNs = rnd64();
                System.out.println(hex(m.encode()));
            }
            return;
        }
        if (args.length == 2 && args[0].equals("decode")) {
            List<String> lines = Files.readAllLines(Paths.get(args[1]));
            int n = 0;
            for (String line : lines) {
                byte[] b = new byte[line.length() / 2];
                for (int i = 0; i < b.length; i++) b[i] = (byte) Integer.parseInt(line.substring(2 * i, 2 * i + 2), 16);
                Msg m = A6lEinkCaptureProtocol.decode(b);
                if (m == null || !hex(m.encode()).equals(line)) throw new AssertionError("line " + n);
                byte[] bad = b.clone();
                bad[0] ^= 1;
                if (A6lEinkCaptureProtocol.decode(bad) != null) throw new AssertionError("bad magic accepted");
                bad = b.clone();
                bad[4] = 9;
                if (A6lEinkCaptureProtocol.decode(bad) != null) throw new AssertionError("bad version accepted");
                bad = b.clone();
                bad[6] = 0;
                if (A6lEinkCaptureProtocol.decode(bad) != null) throw new AssertionError("type 0 accepted");
                n++;
            }
            if (A6lEinkCaptureProtocol.decode(new byte[63]) != null) throw new AssertionError("short message accepted");
            if (A6lEinkCaptureProtocol.SIZE != 64 || !A6lEinkCaptureProtocol.SOCKET_NAME.equals("a6l_eink_fcap")) {
                throw new AssertionError("constants");
            }
            System.out.println("FCAP_JAVA_PROTOCOL_PASS " + n);
            return;
        }
        throw new IllegalArgumentException("usage: vectors | decode FILE");
    }
}
