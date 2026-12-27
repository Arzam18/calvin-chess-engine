package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.evaluation.NNUE;
import com.kelseyde.calvin.utils.notation.FEN;

import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Reads FENs from stdin and prints Java's exact static NNUE evaluation for each. */
public final class JavaEvalBatchParityDriver {
    private JavaEvalBatchParityDriver() {}

    public static void main(String[] args) throws Exception {
        BufferedReader reader = new BufferedReader(new InputStreamReader(System.in));
        String fen;
        int index = 0;
        while ((fen = reader.readLine()) != null) {
            if (fen.isBlank()) continue;
            Board board = FEN.parse(fen).toBoard();
            NNUE evaluator = new NNUE(board);
            System.out.println("EVAL " + index + " " + evaluator.evaluate());
            index++;
        }
        if (index == 0) throw new IllegalArgumentException("no FEN positions received");
    }
}
