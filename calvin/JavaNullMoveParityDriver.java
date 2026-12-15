package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.utils.notation.FEN;

/** Small Java runtime oracle for the null-move board-state semantics. */
public final class JavaNullMoveParityDriver {
    private JavaNullMoveParityDriver() {}

    public static void main(String[] args) {
        if (args.length < 1) {
            throw new IllegalArgumentException("usage: <fen>");
        }
        String fen = String.join(" ", args);
        Board board = FEN.parse(fen).toBoard();
        String initial = FEN.fromBoard(board).value();
        board.makeNullMove();
        String afterNull = FEN.fromBoard(board).value();
        board.unmakeNullMove();
        String afterUndo = FEN.fromBoard(board).value();
        System.out.println("INITIAL " + initial);
        System.out.println("NULL " + afterNull);
        System.out.println("UNDO " + afterUndo);
    }
}
