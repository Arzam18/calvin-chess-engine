package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.engine.EngineConfig;
import com.kelseyde.calvin.tables.tt.TranspositionTable;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.utils.notation.FEN;
import java.time.Duration;
import java.time.Instant;

/** Test-only Java oracle for deterministic, zero-network search parity checks. */
public final class JavaSearchParityDriver {
    private JavaSearchParityDriver() {}

    public static void main(String[] args) {
        if (args.length < 2) throw new IllegalArgumentException("usage: <depth-limit> <fen>");
        int depthLimit = Integer.parseInt(args[0]);
        String fen = String.join(" ", java.util.Arrays.copyOfRange(args, 1, args.length));
        UCI.setOutputEnabled(true);
        EngineConfig config = new EngineConfig();
        TranspositionTable tt = new TranspositionTable(16);
        ThreadData td = new ThreadData(0);
        Searcher searcher = new Searcher(config, tt, td);
        Board board = FEN.parse(fen).toBoard();
        searcher.setPosition(board);
        Instant start = Instant.now();
        SearchLimits limits = new SearchLimits(config, start, Duration.ofDays(1), Duration.ofDays(1), -1, -1, depthLimit);
        SearchResult result = searcher.search(limits);
        for (com.kelseyde.calvin.board.Move move : new com.kelseyde.calvin.movegen.MoveGenerator().generateMoves(board)) {
            System.out.printf("ROOTMOVE %s %d%n", com.kelseyde.calvin.board.Move.toUCI(move), td.nodes(move));
        }
        System.out.printf("RESULT depth=%d score=%d move=%s nodes=%d seldepth=%d%n",
                result.depth(), result.eval(), result.move() == null ? "0000" : com.kelseyde.calvin.board.Move.toUCI(result.move()),
                result.nodes(), result.seldepth());
    }
}
