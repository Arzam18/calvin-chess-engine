package com.kelseyde.calvin.evaluation;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.evaluation.NNUE;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.utils.notation.FEN;

import java.util.ArrayList;
import java.util.List;
import java.util.Random;
import java.util.stream.Collectors;

/** Emits deterministic legal move traces and Java's incremental official-network eval at every ply. */
public final class JavaOfficialMoveTraceDriver {
    private JavaOfficialMoveTraceDriver() {}

    private static int trace(String name, String fen, boolean chess960, int maxPlies, long seed) {
        UCI.Options.chess960 = chess960;
        Board board = FEN.parse(fen).toBoard();
        NNUE nnue = new NNUE(board);
        MoveGenerator generator = new MoveGenerator();
        Random random = new Random(seed);
        List<String> moves = new ArrayList<>();
        List<Integer> evals = new ArrayList<>();
        for (int ply = 0; ply < maxPlies; ply++) {
            List<Move> legal = generator.generateMoves(board);
            if (legal.isEmpty()) break;
            Move move = legal.get(random.nextInt(legal.size()));
            String uci = Move.toUCI(move);
            nnue.makeMove(board, move);
            if (!board.makeMove(move)) throw new AssertionError(name + " rejected generated move " + uci);
            moves.add(uci);
            evals.add(nnue.evaluate());
        }
        if (moves.isEmpty()) throw new AssertionError(name + " produced no legal moves");
        String moveField = String.join(",", moves);
        String evalField = evals.stream().map(String::valueOf).collect(Collectors.joining(","));
        List<Integer> undoEvals = new ArrayList<>();
        while (!moves.isEmpty()) {
            nnue.unmakeMove();
            board.unmakeMove();
            undoEvals.add(nnue.evaluate());
            moves.remove(moves.size() - 1);
        }
        String undoField = undoEvals.stream().map(String::valueOf).collect(Collectors.joining(","));
        // Keep the forward move list in its original order for native replay.
        if (moveField.split(",").length != evals.size()) throw new AssertionError("trace move count changed");
        System.out.println("TRACE\t" + name + "\t" + (chess960 ? "1" : "0") + "\t" + fen
                + "\t" + moveField + "\t" + evalField + "\t" + undoField);
        System.err.println("JAVA_MOVE_TRACE " + name + " plies=" + evals.size() + " undos=" + undoEvals.size());
        return evals.size();
    }

    public static void main(String[] args) {
        int total = 0;
        total += trace("startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false, 96, 0x750001L);
        total += trace("kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", false, 80, 0x750002L);
        total += trace("pawn-endgame", "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1", false, 64, 0x750003L);
        total += trace("promotion-race", "4k3/P7/8/8/8/8/7p/4K3 w - - 0 1", false, 40, 0x750004L);
        total += trace("chess960", "4k3/8/8/8/8/8/8/5KR1 w G - 0 1", true, 40, 0x750005L);
        System.err.println("JAVA_MOVE_TRACE_TOTAL plies=" + total);
    }
}
