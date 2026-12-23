package io.github.somecomputerguy.paintsplash;

final class Pictures {
    static final int NOTHING = 0, GAME = 1, PAD = 2, ONE = 3, DARK = 4;
    static final int NO_DISPLAY = 0, SECOND = 1, TV = 2, BELOW = 3;
    static final int SINGLE_ON = 1;
    static final int NEEDS_PAD = 4 | 32 | 64;
    static final float LEAST_SQUARE = 0.8f, MOST_SQUARE = 1.2f;

    final int own, padOn, tv;
    final boolean padJoined, gameJoined;

    private Pictures(int own, int padOn, int tv, boolean padJoined, boolean gameJoined) {
        this.own = own;
        this.padOn = padOn;
        this.tv = tv;
        this.padJoined = padJoined;
        this.gameJoined = gameJoined;
    }

    private Pictures(int own, int padOn, int tv) { this(own, padOn, tv, false, false); }

    static Pictures whole() { return new Pictures(ONE, NO_DISPLAY, NOTHING); }

    boolean one() { return own == ONE || tv == ONE; }

    boolean cutsSwap() { return own == GAME && (padOn == SECOND || padOn == BELOW); }

    static boolean second(boolean builtIn, boolean single, boolean onTv) { return builtIn && !single && !onTv; }

    static boolean square(float w, float h) { return w >= h * LEAST_SQUARE && w <= h * MOST_SQUARE; }

    static int gameLines(int w, int h) { return Math.min(h, Math.round(w * 9 / 16f)); }

    static Pictures wanted(boolean builtInSecond, boolean tvThere, boolean onTv, boolean padJoined, boolean gameJoined, boolean single, int tvRole) {
        return wanted(builtInSecond, tvThere, onTv, padJoined, gameJoined, single, tvRole, false);
    }

    static Pictures wanted(boolean builtInSecond, boolean tvThere, boolean onTv, boolean padJoined, boolean gameJoined, boolean single, int tvRole, boolean below) {
        boolean second = second(builtInSecond, single, onTv), tv = tvThere && !onTv;
        if (gameJoined) return new Pictures(PAD, NO_DISPLAY, NOTHING, padJoined, true);
        if (padJoined) return new Pictures(GAME, NO_DISPLAY, NOTHING, true, false);
        if (tv && tvRole == Displays.PUT_DOWN) return new Pictures(DARK, NO_DISPLAY, ONE);
        if (tv && tvRole == Displays.IN_HAND) return second ? new Pictures(DARK, SECOND, GAME) : new Pictures(PAD, NO_DISPLAY, GAME);
        if (second) return new Pictures(GAME, SECOND, NOTHING);
        if (tv) return new Pictures(GAME, TV, NOTHING);
        return below ? new Pictures(GAME, BELOW, NOTHING) : new Pictures(ONE, NO_DISPLAY, NOTHING);
    }

    boolean possible(boolean builtInSecond, boolean tvThere, boolean padJoined, boolean gameJoined) {
        return (padOn != SECOND || builtInSecond) && (padOn != TV && tv == NOTHING || tvThere) && this.padJoined == padJoined && this.gameJoined == gameJoined;
    }

    static Pictures next(Pictures was, Pictures wanted, boolean started, boolean wasPossible, boolean gameDrawsOne) {
        if (!started || was == null || was.one() == wanted.one() || !wasPossible) return wanted;
        return gameDrawsOne == wanted.one() ? wanted : was;
    }

    int padWindow(boolean started, boolean resumed) { return started && (resumed || padOn == BELOW) ? padOn : NO_DISPLAY; }

    int artWindow(boolean started, boolean resumed) { return !started && resumed && padOn != BELOW ? padOn : NO_DISPLAY; }

    int tvWindow(boolean started, boolean resumed, boolean menuOpen) { return started && resumed && !(tv == ONE && menuOpen) ? tv : NOTHING; }

    int ownNow(boolean tvShows, boolean padWindowUp) {
        if (tv != NOTHING && !tvShows) return tv;
        return own == DARK && tv == GAME && !padWindowUp ? PAD : own;
    }

    static boolean padPicture(int shown, int gameState, int offTvBit) {
        return shown == PAD || shown == GAME && (gameState & offTvBit) != 0 || shown == ONE && (gameState & (offTvBit | NEEDS_PAD)) != 0;
    }

    @Override
    public boolean equals(Object o) {
        if (!(o instanceof Pictures)) return false;
        Pictures p = (Pictures) o;
        return own == p.own && padOn == p.padOn && tv == p.tv && padJoined == p.padJoined && gameJoined == p.gameJoined;
    }

    @Override
    public int hashCode() { return own + 8 * padOn + 32 * tv + (padJoined ? 256 : 0) + (gameJoined ? 512 : 0); }

    @Override
    public String toString() { return "own " + own + " pad on " + padOn + " tv " + tv; }
}
