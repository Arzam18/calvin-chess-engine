package com.kelseyde.calvin.evaluation;

import com.kelseyde.calvin.board.Bits.File;
import com.kelseyde.calvin.board.Bits.Square;

/**
 * Java oracle for native king-bucket and horizontal-mirror parity.
 * Read the live NNUE configuration instead of maintaining a second bucket map.
 */
public final class JavaKingStateParityDriver {

    private static int bucket(int square, boolean white) {
        int oriented = white ? square : Square.flipRank(square);
        return NNUE.NETWORK.inputBuckets()[oriented];
    }

    private static boolean mirror(int square) {
        return NNUE.NETWORK.horizontalMirror() && File.of(square) > 3;
    }

    public static void main(String[] args) {
        if (NNUE.NETWORK.inputBuckets() == null || NNUE.NETWORK.inputBuckets().length != 64
                || NNUE.NETWORK.inputBucketCount() != 16) {
            throw new IllegalStateException("Expected Calvin's 64-square, 16-bucket NNUE configuration");
        }

        for (int perspective = 0; perspective < 2; perspective++) {
            boolean white = perspective == 0;
            for (int king = 0; king < 64; king++) {
                int oriented = white ? king : Square.flipRank(king);
                System.out.println("KINGSTATE " + perspective + " " + king + " " + oriented + " " +
                    bucket(king, white) + " " + (mirror(king) ? 1 : 0));
            }
        }

        for (int perspective = 0; perspective < 2; perspective++) {
            boolean white = perspective == 0;
            for (int from = 0; from < 64; from++) {
                for (int to = 0; to < 64; to++) {
                    int oldBucket = bucket(from, white), newBucket = bucket(to, white);
                    boolean oldMirror = mirror(from), newMirror = mirror(to);
                    boolean refresh = oldBucket != newBucket || oldMirror != newMirror;
                    System.out.println("KINGTRANS " + perspective + " " + from + " " + to + " " +
                        oldBucket + " " + newBucket + " " + (oldMirror ? 1 : 0) + " " +
                        (newMirror ? 1 : 0) + " " + (refresh ? 1 : 0));
                }
            }
        }
    }
}
