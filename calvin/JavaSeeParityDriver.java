package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.engine.EngineConfig;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.utils.notation.FEN;
import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Test-only Java oracle for the integer exchange value represented by SEE.see(). */
public final class JavaSeeParityDriver {
    private JavaSeeParityDriver() {}

    public static void main(String[] args) throws Exception {
        EngineConfig config = new EngineConfig();
        MoveGenerator generator = new MoveGenerator();
        try (BufferedReader input = new BufferedReader(new InputStreamReader(System.in))) {
            String row;
            while ((row = input.readLine()) != null) {
                if (row.isBlank()) continue;
                String[] fields = row.split("\\|", 2);
                if (fields.length != 2) throw new IllegalArgumentException("expected id|fen: " + row);
                UCI.Options.chess960 = false;
                Board board = FEN.parse(fields[1]).toBoard();
                System.out.println("SEE_BEGIN " + fields[0]);
                for (Move move : generator.generateMoves(board)) {
                    int low = -8192, high = 8192;
                    while (low < high) {
                        int mid = low + (high - low + 1) / 2;
                        if (SEE.see(config, board, move, mid)) low = mid;
                        else high = mid - 1;
                    }
                    System.out.printf("SEEVALUE %s %d%n", Move.toUCI(move), low);
                }
                System.out.println("SEE_END " + fields[0]);
            }
        }
    }
}
