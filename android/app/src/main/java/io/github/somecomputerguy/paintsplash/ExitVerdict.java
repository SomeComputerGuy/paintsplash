package io.github.somecomputerguy.paintsplash;

final class ExitVerdict {
    private static final int REASON_SIGNALED = 2;
    private static final int REASON_CRASH = 4;
    private static final int REASON_CRASH_NATIVE = 5;
    private static final int REASON_ANR = 6;
    private static final int SIGKILL = 9;
    private static final int REASON_PACKAGE_UPDATED = 16;
    private static final int IMPORTANCE_PERCEPTIBLE = 230;

    private ExitVerdict() {}

    static boolean isCrash(int reason, int status, int importance, long timestamp, long updatedAt, boolean hasTrace) {
        if (importance > IMPORTANCE_PERCEPTIBLE || timestamp <= updatedAt) return false;
        switch (reason) {
            case REASON_CRASH:
            case REASON_CRASH_NATIVE:
            case REASON_ANR:
                return true;
            case REASON_SIGNALED:
                return status != SIGKILL || hasTrace;
            default:
                return false;
        }
    }

    static boolean killedByUpdate(int reason, long timestamp, long updatedAt) {
        return reason == REASON_PACKAGE_UPDATED || timestamp <= updatedAt;
    }
}
