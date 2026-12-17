package io.github.somecomputerguy.paintsplash;

import java.util.ArrayList;
import java.util.List;

final class LocalNetwork {
    static final String PERMISSION = "android.permission.ACCESS_LOCAL_NETWORK";
    static final int FIRST_SDK = 37;
    static final int REQUEST = 41;

    interface Access {
        boolean granted();
        void request(String permission, int code);
        void denied();
    }

    private final int sdk;
    private final Access access;
    private final List<Runnable> waiting = new ArrayList<>();
    private boolean asking;

    LocalNetwork(int sdk, Access access) {
        this.sdk = sdk;
        this.access = access;
    }

    boolean allowed() {
        return sdk < FIRST_SDK || access.granted();
    }

    void use(Runnable then) {
        if (allowed()) {
            then.run();
            return;
        }
        waiting.add(then);
        if (asking) return;
        asking = true;
        access.request(PERMISSION, REQUEST);
    }

    boolean onResult(int code, int[] results) {
        if (code != REQUEST) return false;
        asking = false;
        List<Runnable> run = new ArrayList<>(waiting);
        waiting.clear();
        if (allowed()) {
            for (Runnable r : run) r.run();
        } else if (!run.isEmpty() && results.length > 0) {
            access.denied();
        }
        return true;
    }
}
