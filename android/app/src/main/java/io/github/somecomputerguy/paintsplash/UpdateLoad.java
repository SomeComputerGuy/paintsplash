package io.github.somecomputerguy.paintsplash;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;

import javax.net.ssl.HttpsURLConnection;

final class UpdateLoad {
    private UpdateLoad() {}

    static final class NotGenuine extends IOException {
        NotGenuine(String what) { super(what); }
    }

    static final class Limited extends IOException {
        final long again;

        Limited(long again) {
            super("GitHub's limit");
            this.again = again;
        }
    }

    interface Progress { boolean goOn(long done, long total); }

    private static final int TIMEOUT_MS = 10000, REDIRECTS = 5, MOST_TEXT = 8 << 20;
    private static final int LATEST_PAGE = 0, LATEST = 1, ALL = 2;
    private static volatile HttpsURLConnection loading;

    private static HttpsURLConnection open(String url) throws IOException {
        if (!Native.updateAllowed(url)) throw new NotGenuine("address " + url);
        HttpsURLConnection c = (HttpsURLConnection) new URL(url).openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(TIMEOUT_MS);
        c.setReadTimeout(TIMEOUT_MS);
        c.setUseCaches(false);
        c.setRequestProperty("User-Agent", "PaintSplash");
        c.setRequestProperty("Accept-Encoding", "identity");
        return c;
    }

    private static boolean redirect(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

    private static HttpsURLConnection follow(String url) throws IOException {
        for (int i = 0; i <= REDIRECTS; i++) {
            HttpsURLConnection c = open(url);
            if (!redirect(c.getResponseCode())) return c;
            String to = c.getHeaderField("Location");
            c.disconnect();
            if (to == null) break;
            url = new URL(new URL(url), to).toString();
        }
        throw new IOException("too many redirects");
    }

    private static String newest() throws IOException {
        HttpsURLConnection c = open(Native.updateAddresses()[LATEST_PAGE]);
        try {
            String to = redirect(c.getResponseCode()) ? c.getHeaderField("Location") : null, tag = to == null ? "" : Native.updateTag(to);
            if (tag.isEmpty()) throw new IOException("no release: " + c.getResponseCode() + " " + to);
            return tag;
        } finally {
            c.disconnect();
        }
    }

    static String[] check(String own, boolean pre, long notBefore) throws IOException {
        if (!pre && !Native.updateNewer(newest(), own)) return new String[] {"0", "", "", "0", "", "0", ""};
        long now = System.currentTimeMillis() / 1000;
        if (now < notBefore && notBefore <= now + 3600) throw new Limited(notBefore);
        HttpsURLConnection c = follow(Native.updateAddresses()[pre ? ALL : LATEST]);
        try {
            int status = c.getResponseCode();
            if (status == 403 || status == 429)
                throw new Limited(Native.updateAgainAt(now, c.getHeaderFieldLong("Retry-After", -1), c.getHeaderFieldLong("X-RateLimit-Remaining", -1), c.getHeaderFieldLong("X-RateLimit-Reset", 0)));
            if (status != HttpURLConnection.HTTP_OK) throw new IOException("status " + status);
            ByteArrayOutputStream all = new ByteArrayOutputStream();
            byte[] b = new byte[1 << 14];
            try (InputStream in = c.getInputStream()) {
                for (int n; (n = in.read(b)) > 0; ) {
                    all.write(b, 0, n);
                    if (all.size() > MOST_TEXT) throw new IOException("answer too long");
                }
            }
            return new String(Native.updateFind(all.toByteArray(), own, pre), java.nio.charset.StandardCharsets.UTF_8).split("\n", 7);
        } finally {
            c.disconnect();
        }
    }

    static boolean holds(File f, long size, String sha256) throws IOException {
        if (f.length() != size) return false;
        MessageDigest d = sha();
        byte[] b = new byte[1 << 16];
        try (InputStream in = new FileInputStream(f)) {
            for (int n; (n = in.read(b)) > 0; ) d.update(b, 0, n);
        }
        return hex(d).equals(sha256);
    }

    static boolean file(String url, File to, long size, String sha256, Progress progress) throws IOException {
        MessageDigest d = sha();
        HttpsURLConnection c = loading = follow(url);
        try {
            if (c.getResponseCode() != HttpURLConnection.HTTP_OK) throw new IOException("status " + c.getResponseCode());
            long told = c.getContentLengthLong(), done = 0;
            if (told >= 0 && told != size) throw new NotGenuine("size " + told + ", not " + size);
            byte[] b = new byte[1 << 16];
            try (InputStream in = c.getInputStream(); FileOutputStream out = new FileOutputStream(to)) {
                for (int n; (n = in.read(b)) > 0; ) {
                    if ((done += n) > size) throw new NotGenuine("longer than " + size);
                    out.write(b, 0, n);
                    d.update(b, 0, n);
                    if (!progress.goOn(done, size)) return false;
                }
                out.getFD().sync();
            }
            if (done != size) throw new IOException("ended after " + done + " of " + size);
            if (!hex(d).equals(sha256)) throw new NotGenuine("checksum");
            return true;
        } finally {
            loading = null;
            c.disconnect();
        }
    }

    static void stop() {
        HttpsURLConnection c = loading;
        if (c != null) new Thread(c::disconnect, "update-stop").start();
    }

    private static MessageDigest sha() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    private static String hex(MessageDigest d) {
        StringBuilder s = new StringBuilder();
        for (byte v : d.digest()) s.append(Character.forDigit(v >> 4 & 15, 16)).append(Character.forDigit(v & 15, 16));
        return s.toString();
    }
}
