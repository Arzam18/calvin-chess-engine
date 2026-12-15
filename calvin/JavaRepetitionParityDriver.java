package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;

/** Java runtime oracle for Calvin's single-prior-occurrence effective-draw rule. */
public final class JavaRepetitionParityDriver {
    private static final String FEN = "4k3/8/8/8/8/8/8/R3K3 w - - 0 1";
    private static final String[] CYCLE = {"e1f1", "e8f8", "f1e1", "f8e8"};

    private JavaRepetitionParityDriver() {}

    public static void main(String[] args) {
        Board board = Board.from(FEN);
        long initialKey = board.getState().getKey();
        System.out.println("INITIAL_DRAW " + Score.isDraw(board));
        for (String uci : CYCLE) {
            if (!board.makeMove(Move.fromUCI(uci))) {
                throw new IllegalStateException("failed to apply repetition fixture move " + uci);
            }
        }
        System.out.println("AFTER_CYCLE_DRAW " + Score.isDraw(board));
        for (int i = 0; i < CYCLE.length; i++) {
            board.unmakeMove();
        }
        System.out.println("AFTER_UNDO_DRAW " + Score.isDraw(board));
        System.out.println("UNDO_RESTORED " + (board.getState().getKey() == initialKey && board.getPly() == 0));
    }
}
