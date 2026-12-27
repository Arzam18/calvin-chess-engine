package com.kelseyde.calvin.search;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Key;
import com.kelseyde.calvin.utils.notation.FEN;
import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Test-only Java oracle for full, pawn and side-specific non-pawn Zobrist keys. */
public final class JavaHashParityDriver {
    private JavaHashParityDriver() {}

    public static void main(String[] args) throws Exception {
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(System.in))) {
            String fen;
            while ((fen = reader.readLine()) != null) {
                if (fen.isBlank()) continue;
                Board board = FEN.parse(fen).toBoard();
                long[] nonPawn = Key.generateNonPawnKeys(board);
                System.out.printf("HASH %016x %016x %016x %016x%n",
                        Key.generateKey(board), Key.generatePawnKey(board), nonPawn[0], nonPawn[1]);
            }
        }
    }
}
