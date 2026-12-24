package io.github.somecomputerguy.paintsplash;

import java.util.ArrayList;
import java.util.List;

final class SetupNotice {
    enum Line { CHOOSE, FILES_BAD, EXTRACT_FAILED }

    enum Part { WELCOME, PROBLEM, TV_TEXT }

    final Line line;
    final List<Part> details = new ArrayList<>();

    SetupNotice(boolean gameDirExists, boolean extractFailed, boolean tv) {
        line = extractFailed ? Line.EXTRACT_FAILED : gameDirExists ? Line.FILES_BAD : Line.CHOOSE;
        details.add(Part.WELCOME);
        if (gameDirExists || extractFailed) details.add(Part.PROBLEM);
        if (tv) details.add(Part.TV_TEXT);
    }

    boolean error() { return line == Line.FILES_BAD || line == Line.EXTRACT_FAILED; }
}
