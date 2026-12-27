package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.evaluation.NNUE;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.utils.notation.FEN;

/** Emits Java incremental and fresh NNUE results for every legal child of a FEN. */
public final class JavaEvalChildrenDriver {
    private JavaEvalChildrenDriver() {}

    public static void main(String[] args) {
        if (args.length < 1) throw new IllegalArgumentException("usage: <fen>");
        Board board = FEN.parse(String.join(" ", args)).toBoard();
        NNUE incremental = new NNUE(board);
        MoveGenerator generator = new MoveGenerator();
        for (Move move : generator.generateMoves(board)) {
            incremental.makeMove(board, move);
            if (!board.makeMove(move)) throw new AssertionError("failed to make generated move " + Move.toUCI(move));
            int incrementalScore = incremental.evaluate();
            String childFen = FEN.fromBoard(board).value();
            int freshScore = new NNUE(board).evaluate();
            System.out.printf("CHILD %s %d %d %s%n", Move.toUCI(move), incrementalScore, freshScore, childFen);
            incremental.unmakeMove();
            board.unmakeMove();
        }
    }
}
