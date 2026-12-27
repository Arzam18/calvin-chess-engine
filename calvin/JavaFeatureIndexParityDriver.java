package com.kelseyde.calvin.evaluation;

import com.kelseyde.calvin.board.Piece;

/** Exhaustive Java oracle for NNUE feature indexing. */
public final class JavaFeatureIndexParityDriver {
    private JavaFeatureIndexParityDriver() {}

    public static void main(String[] args) {
        for (int piece = 0; piece < 6; piece++) {
            for (int square = 0; square < 64; square++) {
                for (int pieceColour = 0; pieceColour < 2; pieceColour++) {
                    for (int perspective = 0; perspective < 2; perspective++) {
                        for (int mirror = 0; mirror < 2; mirror++) {
                            Feature feature = new Feature(Piece.values()[piece], square, pieceColour == 0);
                            System.out.printf("FEATURE %d %d %d %d %d %d%n", piece, square,
                                    pieceColour, perspective, mirror,
                                    feature.index(perspective == 0, mirror == 1));
                        }
                    }
                }
            }
        }
    }
}
