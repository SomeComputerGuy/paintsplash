package io.github.somecomputerguy.paintsplash;

import java.io.File;

final class FrameGenMarker {
    private final File file;
    private final boolean previousRun;

    FrameGenMarker(File file) {
        this.file = file;
        previousRun = file.exists();
        clear();
    }

    boolean previousRunUsedIt() { return previousRun; }

    void clear() { file.delete(); }
}
