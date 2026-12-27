package com.kelseyde.calvin.utils.notation;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.uci.UCI;
import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Java runtime oracle for SAN.fromMove() over every legal move in each FEN. */
public final class JavaSanParityDriver {
    private JavaSanParityDriver() {}
    public static void main(String[] args) throws Exception {
        MoveGenerator generator = new MoveGenerator();
        try (BufferedReader in = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = in.readLine()) != null) {
                if (line.isBlank()) continue;
                String[] fields = line.split("\\|", 2);
                if (fields.length != 2) throw new IllegalArgumentException("expected id|fen: " + line);
                UCI.Options.chess960 = false;
                Board board = FEN.parse(fields[1]).toBoard();
                for (Move move : generator.generateMoves(board))
                    System.out.printf("SAN %s %s %s%n", fields[0], Move.toUCI(move), SAN.fromMove(move, board));
            }
        }
    }
}
