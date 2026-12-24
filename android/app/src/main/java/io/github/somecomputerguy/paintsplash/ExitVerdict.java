package io.github.somecomputerguy.paintsplash;

final class ExitVerdict {
    private static final int REASON_SIGNALED = 2;
    private static final int REASON_CRASH = 4;
    private static final int REASON_CRASH_NATIVE = 5;
    private static final int REASON_ANR = 6;
    private static final int SIGKILL = 9;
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

    private static final int REASON_USER_REQUESTED = 10;

    static boolean endedInFront(boolean marked, int reason, int importance) {
        if (importance <= IMPORTANCE_PERCEPTIBLE) return marked && reason != REASON_USER_REQUESTED;
        return marked && (reason == REASON_USER_REQUESTED || reason == REASON_CRASH || reason == REASON_CRASH_NATIVE || reason == REASON_ANR);
    }

    private static final int REASON_INITIALIZATION_FAILURE = 7;

    static boolean driverMayHaveFailed(int reason, int status) {
        return reason == REASON_CRASH_NATIVE || reason == REASON_ANR || reason == REASON_INITIALIZATION_FAILURE
                || (reason == REASON_SIGNALED && status != SIGKILL);
    }

}
