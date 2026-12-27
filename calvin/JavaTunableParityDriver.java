package com.kelseyde.calvin.engine;

import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.uci.UCICommand;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

/** Test-only Java oracle for all Java-exposed tunable definitions, setters and derived values. */
public final class JavaTunableParityDriver {
    private JavaTunableParityDriver() {}

    public static void main(String[] args) {
        EngineConfig config = new EngineConfig();
        UCI.setOutputEnabled(false);

        if (args.length > 0) {
            for (int i = 0; i < args.length; i++) {
                String[] pair = args[i].split("=", 2);
                if (pair.length != 2) throw new IllegalArgumentException("expected Name=Value, got " + args[i]);
                String command = "setoption name " + pair[0] + " value " + pair[1];
                config.setTunable(UCICommand.parse(command));
            }
        }

        List<Tunable> tunables = new ArrayList<>(config.getTunables());
        tunables.sort(Comparator.comparing(t -> t.name));
        for (Tunable t : tunables) {
            System.out.printf("TUNABLE\t%s\t%d\t%d\t%d\t%d%n", t.name, t.value, t.min, t.max, t.step);
            System.out.println("SPSA\t" + t.toSPSA());
        }

        int[] see = config.seeValues();
        for (int piece = 0; piece < see.length; piece++) {
            System.out.printf("SEE\t%d\t%d%n", piece, see[piece]);
        }

        int[][][] lmr = config.lmrReductions();
        for (int capture = 0; capture < 2; capture++) {
            for (int depth = 1; depth < lmr[capture].length; depth++) {
                for (int moves = 1; moves < lmr[capture][depth].length; moves++) {
                    System.out.printf("LMR\t%d\t%d\t%d\t%d%n", capture, depth, moves, lmr[capture][depth][moves]);
                }
            }
        }
    }
}
