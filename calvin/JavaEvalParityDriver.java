package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.evaluation.NNUE;
import com.kelseyde.calvin.utils.notation.FEN;

/** Test-only exact NNUE output oracle for deterministic synthetic-network fixtures. */
public final class JavaEvalParityDriver {
    private JavaEvalParityDriver() {}

    public static void main(String[] args) {
        if (args.length < 1) throw new IllegalArgumentException("usage: <fen>");
        String fen = String.join(" ", args);
        Board board = FEN.parse(fen).toBoard();
        NNUE eval = new NNUE(board);
        System.out.println("EVAL " + eval.evaluate());
    }
}
