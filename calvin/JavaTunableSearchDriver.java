package com.kelseyde.calvin.engine;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.search.SearchLimits;
import com.kelseyde.calvin.search.SearchResult;
import com.kelseyde.calvin.search.Searcher;
import com.kelseyde.calvin.search.ThreadData;
import com.kelseyde.calvin.tables.tt.TranspositionTable;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.uci.UCICommand;
import com.kelseyde.calvin.utils.notation.FEN;

import java.time.Duration;
import java.time.Instant;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

/** One-at-a-time Java search oracle for every Java-exposed tunable. */
public final class JavaTunableSearchDriver {
    private JavaTunableSearchDriver() {}

    public static void main(String[] args) {
        if (args.length < 2) throw new IllegalArgumentException("usage: <depth> <fen>");
        int depth = Integer.parseInt(args[0]);
        String fen = String.join(" ", java.util.Arrays.copyOfRange(args, 1, args.length));
        UCI.setOutputEnabled(false);

        List<Tunable> tunables = new ArrayList<>(new EngineConfig().getTunables());
        tunables.sort(Comparator.comparing(t -> t.name));
        TranspositionTable tt = new TranspositionTable(16);

        for (Tunable definition : tunables) {
            EngineConfig config = new EngineConfig();
            int value = definition.value == definition.max ? definition.min : definition.max;
            config.setTunable(UCICommand.parse("setoption name " + definition.name + " value " + value));
            tt.clear();
            ThreadData td = new ThreadData(0);
            Searcher searcher = new Searcher(config, tt, td);
            Board board = FEN.parse(fen).toBoard();
            searcher.setPosition(board);
            Instant start = Instant.now();
            // Java SearchLimits stops when ThreadData.depth reaches maxDepth; after a
            // completed iteration it has already advanced to the next depth.
            // Request one extra internal depth so <depth> completed iterations run.
            SearchLimits limits = new SearchLimits(config, start, Duration.ofDays(1), Duration.ofDays(1), -1, -1, depth + 1);
            SearchResult result = searcher.search(limits);
            System.out.printf("RESULT\t%s\t%d\t%d\t%d\t%s\t%d%n",
                    definition.name, value, result.depth() - 1, result.eval(),
                    result.move() == null ? "0000" : com.kelseyde.calvin.board.Move.toUCI(result.move()), result.nodes());
        }
    }
}
