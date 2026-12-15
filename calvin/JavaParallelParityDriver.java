package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.engine.EngineConfig;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.tables.tt.TranspositionTable;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.utils.notation.FEN;

import java.lang.reflect.Field;
import java.time.Duration;
import java.time.Instant;
import java.util.List;

/** Test-only Java oracle for ParallelSearcher/Lazy-SMP lifecycle and aggregation. */
public final class JavaParallelParityDriver {
    private JavaParallelParityDriver() {}

    @SuppressWarnings("unchecked")
    public static void main(String[] args) throws Exception {
        if (args.length < 3) {
            throw new IllegalArgumentException("usage: <threads> <depth-limit> <fen>");
        }
        int threadCount = Integer.parseInt(args[0]);
        int depthLimit = Integer.parseInt(args[1]);
        String fen = String.join(" ", java.util.Arrays.copyOfRange(args, 2, args.length));
        UCI.setOutputEnabled(false);

        EngineConfig config = new EngineConfig();
        TranspositionTable tt = new TranspositionTable(16);
        ParallelSearcher parallel = new ParallelSearcher(config, new MoveGenerator(), tt);
        parallel.setThreadCount(threadCount);
        Board board = FEN.parse(fen).toBoard();
        parallel.setPosition(board);
        Instant start = Instant.now();
        SearchLimits limits = new SearchLimits(config, start, Duration.ofDays(1), Duration.ofDays(1),
                -1, -1, depthLimit);
        SearchResult result = parallel.search(limits);

        Field searchersField = ParallelSearcher.class.getDeclaredField("searchers");
        searchersField.setAccessible(true);
        List<Searcher> searchers = (List<Searcher>) searchersField.get(parallel);
        if (searchers.size() != threadCount) {
            throw new AssertionError("expected " + threadCount + " searchers, found " + searchers.size());
        }

        long totalNodes = 0;
        SearchResult selected = new SearchResult(0, null, 0, 0, 0, 0, 0);
        int selectedThread = -1;
        for (int i = 0; i < searchers.size(); i++) {
            ThreadData td = searchers.get(i).td;
            SearchResult candidate = SearchResult.of(td, limits);
            totalNodes += td.nodes;
            // Match ParallelSearcher.selectResult(): equal depths select the later worker.
            if (selectedThread < 0 || selected.depth() <= candidate.depth()) {
                selected = candidate;
                selectedThread = i;
            }
            System.out.printf("PARALLEL_THREAD %d depth=%d score=%d move=%s nodes=%d seldepth=%d%n",
                    i, td.depth, td.bestScore(), td.bestMove() == null ? "0000" :
                            com.kelseyde.calvin.board.Move.toUCI(td.bestMove()), td.nodes, td.seldepth);
        }
        if (result.nodes() != totalNodes) {
            throw new AssertionError("aggregate node mismatch: result=" + result.nodes() + " workers=" + totalNodes);
        }
        if (result.depth() != selected.depth() || result.eval() != selected.eval()
                || result.seldepth() != selected.seldepth()
                || !java.util.Objects.equals(result.move(), selected.move())) {
            throw new AssertionError("selected result does not match Java deepest/later-tie reduction");
        }
        System.out.printf("PARALLEL_RESULT selected=%d depth=%d score=%d move=%s nodes=%d seldepth=%d%n",
                selectedThread, result.depth(), result.eval(), result.move() == null ? "0000" :
                        com.kelseyde.calvin.board.Move.toUCI(result.move()), result.nodes(), result.seldepth());
    }
}
