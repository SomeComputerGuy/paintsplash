package io.github.somecomputerguy.paintsplash;

import java.util.ArrayList;
import java.util.List;

final class SetupNotice {
    enum Line { CHOOSE, COPY, FILES_BAD, EXTRACT_FAILED }

    enum Part { WELCOME, SETUP_TEXT, PROBLEM, TV_TEXT, TV_SCREEN }

    final Line line;
    final List<Part> details = new ArrayList<>();

    SetupNotice(boolean buildsCode, boolean gameDirExists, boolean extractFailed, boolean picker, boolean tv, boolean remotePlay) {
        line = extractFailed ? Line.EXTRACT_FAILED : gameDirExists ? Line.FILES_BAD : picker ? Line.CHOOSE : Line.COPY;
        if (!buildsCode) details.add(Part.SETUP_TEXT);
        else {
            details.add(Part.WELCOME);
            if (gameDirExists || extractFailed) details.add(Part.PROBLEM);
        }
        if (tv || !picker) details.add(Part.TV_TEXT);
        if (tv && remotePlay) details.add(Part.TV_SCREEN);
    }

    boolean error() { return line == Line.FILES_BAD || line == Line.EXTRACT_FAILED; }
}
