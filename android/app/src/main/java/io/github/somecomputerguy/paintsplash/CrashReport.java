package io.github.somecomputerguy.paintsplash;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.GZIPOutputStream;

final class CrashReport {
    static final String NEW_ISSUE = "https://github.com/SomeComputerGuy/paintsplash/issues/new";
    static final int URL_MAX = 7500;
    static final int PASTE_MAX = 60000;
    private static final int HEAD_MAX = 20000;
    private static final String SESSION = "  [log of this start]";
    private static final String[] LOG_PARTS = {"--- last log lines ---", "  [log of the run]", "  [log of the previous run]", "  [crash buffer]",
            "  [trace]", "  [tombstone]", SESSION};

    static final String[] NAMES = {"App version", "Android", "Device", "SoC", "GPU and driver", "Game release", "Game code", "What happened",
            "Android's description"};
    static final String GRAPHICS = "graphics: ", DRIVER_CHOSEN = "; driver chosen: ", GAME_LOG = "GAME LOG ";

    final String title, header, url, paste, fullText;
    final String[] facts;

    private CrashReport(String[] facts, String title, String header, String url, String paste, String fullText) {
        this.facts = facts;
        this.title = title;
        this.header = header;
        this.url = url;
        this.paste = paste;
        this.fullText = fullText;
    }

    static CrashReport build(String log, String session, String pasteHint, String graphicsNow) {
        String text = clean(log);
        if (!session.isEmpty()) text += (text.endsWith("\n") ? "" : "\n") + SESSION + "\n" + clean(session);
        if (!text.endsWith("\n")) text += "\n";
        int cut = text.length();
        for (String p : LOG_PARTS) {
            int at = text.startsWith(p) ? 0 : text.indexOf("\n" + p);
            if (at >= 0) cut = Math.min(cut, at == 0 ? 0 : at + 1);
        }
        String head = text.substring(0, cut), logs = text.substring(cut);
        if (head.length() > HEAD_MAX) head = head.substring(0, head.lastIndexOf('\n', HEAD_MAX) + 1) + "    (the rest of this part was left out to fit)\n";

        String[] facts = facts(head, logs, graphicsNow);
        boolean user = head.startsWith(GAME_LOG);
        String title = shorten((user ? "Report: " + facts[0] : facts[0] + ": " + facts[7]) + " on " + facts[2], 200);
        String summary = "<details><summary>Paint Splash " + (user ? "game log" : "crash report") + "</summary>\n\n";
        String header = null, url = null;
        for (int cap = 400; cap >= 10; cap /= 2) {
            header = header(facts, cap, pasteHint);
            url = NEW_ISSUE + "?title=" + encode(title) + "&body=" + encode(header);
            if (url.length() <= URL_MAX) break;
        }

        String fence = fence(head + logs);
        String plain = summary + fence + "text\n" + head + logs + fence + "\n\n</details>\n";
        if (plain.length() <= PASTE_MAX) return new CrashReport(facts, title, header, url, plain, head + logs);

        List<Part> parts = parts(logs);
        String headFence = fence(head);
        while (true) {
            StringBuilder s = new StringBuilder();
            int left = 0;
            for (Part p : parts) {
                s.append(p.render());
                left += p.dropped;
            }
            String packedLogs = s.toString();
            String b64 = java.util.Base64.getMimeEncoder(76, new byte[] {'\n'}).encodeToString(gzip(packedLogs));
            String paste = summary + headFence + "text\n" + head + headFence
                    + "\n\nThe logs are packed with gzip and base64 to fit into one issue" + (left > 0 ? "; " + left + " early log lines were left out to fit" : "")
                    + ".\n\n```base64\n" + b64 + "\n```\n\n</details>\n";
            Part big = null;
            for (Part p : parts)
                if (big == null || p.lines.size() > big.lines.size()) big = p;
            if (paste.length() <= PASTE_MAX || big == null || big.lines.isEmpty())
                return new CrashReport(facts, title, header, url, paste, head + packedLogs);
            double keep = Math.min(7 / 8.0, 0.95 * PASTE_MAX / paste.length());
            int drop = Math.max(1, (int) (big.lines.size() * (1 - keep)));
            big.lines.subList(0, drop).clear();
            big.dropped += drop;
        }
    }

    private static final class Part {
        final String heading;
        final List<String> lines = new ArrayList<>();
        int dropped;

        Part(String heading) { this.heading = heading; }

        String render() {
            StringBuilder s = new StringBuilder();
            if (heading != null) s.append(heading).append('\n');
            if (dropped > 0) s.append("    (").append(dropped).append(" earlier lines left out to fit)\n");
            for (String l : lines) s.append(l).append('\n');
            return s.toString();
        }
    }

    private static List<Part> parts(String logs) {
        List<Part> out = new ArrayList<>();
        Part cur = null;
        for (String l : logs.substring(0, logs.length() - 1).split("\n", -1)) {
            boolean heading = false;
            for (String p : LOG_PARTS) heading |= l.equals(p);
            if (heading || cur == null) {
                cur = new Part(heading ? l : null);
                out.add(cur);
                if (heading) continue;
            }
            cur.lines.add(l);
        }
        return out;
    }

    private static byte[] gzip(String s) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        try (GZIPOutputStream z = new GZIPOutputStream(b)) {
            z.write(s.getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            throw new IllegalStateException(e);
        }
        return b.toByteArray();
    }

    private static String fence(String s) {
        int run = 0, longest = 0;
        for (int i = 0; i < s.length(); i++) {
            run = s.charAt(i) == '`' ? run + 1 : 0;
            longest = Math.max(longest, run);
        }
        return "`".repeat(Math.max(3, longest + 1));
    }

    private static String encode(String s) {
        try {
            return URLEncoder.encode(s, "UTF-8").replace("+", "%20");
        } catch (java.io.UnsupportedEncodingException e) {
            throw new IllegalStateException(e);
        }
    }

    private static String shorten(String s, int max) { return s.length() <= max ? s : s.substring(0, max - 3) + "..."; }

    private static final Pattern APP = Pattern.compile("(?m)^\\s*App (.+?), Android (\\S+) \\(API (\\d+)\\), (.*)$");
    private static final Pattern GPU = Pattern.compile("(?m)^\\s*GPU ([^(].*), driver (.+)$");
    private static final Pattern VK_GPU = Pattern.compile("\\[vk\\] using: (.+), queue family");
    private static final Pattern VK_DRIVER = Pattern.compile("\\[vk\\] driver: (.+)");
    private static final Pattern APP_GPU = Pattern.compile("(?m)^\\s*" + GRAPHICS + "(.+)" + DRIVER_CHOSEN + "(.+)$");
    private static final Pattern COMMIT = Pattern.compile("(?m)^\\s*app commit (\\S+?),? ");
    private static final Pattern BOOT_COMMIT = Pattern.compile("\\[boot\\] \\S+ \\((\\S+)\\)");
    private static final Pattern CODE = Pattern.compile("(?m)game code (\\w+)");
    private static final Pattern RELEASE = Pattern.compile("(?m)^\\s*(release (\\S+) \\(entry|game files: (CS-\\w+))");
    private static final Pattern WHAT = Pattern.compile("(?m)^(CRASH|EXIT): (.+)$");
    private static final Pattern DESCRIPTION = Pattern.compile("(?m)^\\s*description: (.+)$");

    private static String find(Pattern p, String s, int group) {
        Matcher m = p.matcher(s);
        String found = null;
        while (m.find()) found = m.group(group).trim();
        return found;
    }

    private static String or(String a, String b) { return a != null ? a : b != null ? b : "unknown"; }

    private static String[] facts(String head, String logs, String graphicsNow) {
        String version = "unknown", android = "unknown", device = "unknown", soc = "unknown";
        Matcher m = APP.matcher(head);
        if (m.find()) {
            version = m.group(1);
            android = m.group(2) + " (API " + m.group(3) + ")";
            String[] rest = m.group(4).split(", ");
            if (rest.length >= 3) {
                soc = rest[rest.length - 2];
                device = String.join(", ", java.util.Arrays.copyOf(rest, rest.length - 2));
            } else device = rest[0];
        }
        String commit = or(find(COMMIT, head, 1), find(BOOT_COMMIT, logs, 1));
        String gpu = find(GPU, head, 1) != null ? find(GPU, head, 1) + ", " + find(GPU, head, 2)
                : find(VK_GPU, logs, 1) != null ? find(VK_GPU, logs, 1) + ", " + or(find(VK_DRIVER, logs, 1), null)
                : find(APP_GPU, head, 1) != null ? find(APP_GPU, head, 1) + ", " + find(APP_GPU, head, 2)
                : find(APP_GPU, graphicsNow, 1) != null ? find(APP_GPU, graphicsNow, 1) + ", " + find(APP_GPU, graphicsNow, 2) : "unknown";
        Matcher w = WHAT.matcher(head);
        String what = w.find() ? w.group(2).trim() : head.startsWith(GAME_LOG) ? "no crash: game log sent by the user" : "unknown";
        String description = find(DESCRIPTION, head, 1);
        if (description == null || description.equals("-")) description = "none";
        Matcher r = RELEASE.matcher(head);
        String release = r.find() ? or(r.group(2), r.group(3)) : "unknown";
        return new String[] {version + (commit.equals("unknown") ? "" : ", commit " + commit), android, device, soc, gpu, release,
                or(find(CODE, head, 1), null), what, description};
    }

    private static String header(String[] f, int cap, String pasteHint) {
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < NAMES.length; i++) s.append("**").append(NAMES[i]).append(":** ").append(shorten(f[i], cap)).append('\n');
        return s.append('\n').append(pasteHint).append("\n\n").toString();
    }

    private static final Pattern ID = Pattern.compile("(^|\\s)\\S*(device_id|android_id|serialno)=\\S*");

    private static String clean(String text) {
        StringBuilder s = new StringBuilder(text.length());
        String[] lines = text.split("\n", -1);
        for (int i = 0; i < lines.length; i++) {
            if (i > 0) s.append('\n');
            s.append(scrub(ID.matcher(lines[i]).replaceAll("")));
        }
        return s.toString();
    }

    private static final Pattern[] PERSONAL = {
            Pattern.compile("content://[^\\s\"')]+"),
            Pattern.compile("[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\\.[A-Za-z0-9-]+)*\\.[A-Za-z]{2,}"),
            Pattern.compile("(?<![0-9A-Fa-f:])[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}(?![0-9A-Fa-f:])"),
            Pattern.compile("(?<![\\d.])((25[0-5]|2[0-4]\\d|1?\\d?\\d)\\.){3}(25[0-5]|2[0-4]\\d|1?\\d?\\d)(?![\\d.])")};
    private static final String[] PERSONAL_AS = {"content://...", "<email>", "<mac>", "<ip>"};

    static String scrub(String l) {
        for (int i = 0; i < PERSONAL.length; i++) l = PERSONAL[i].matcher(l).replaceAll(PERSONAL_AS[i]);
        return l.replaceAll("(/[^\\s/:,;)\"']+)+/([^\\s/:,;)\"']+)", ".../$2");
    }
}
