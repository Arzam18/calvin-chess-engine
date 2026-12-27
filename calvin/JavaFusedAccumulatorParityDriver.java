package com.kelseyde.calvin.evaluation;

import com.kelseyde.calvin.board.Piece;
import com.kelseyde.calvin.evaluation.Accumulator.AccumulatorUpdate;

/** Direct Java Accumulator.apply() oracle for the native fused-update diagnostic. */
public final class JavaFusedAccumulatorParityDriver {
    private static int state = 0x6d2b79f5;
    private static int next() {
        state ^= state << 13;
        state ^= state >>> 17;
        state ^= state << 5;
        return state;
    }
    private static long hashShort(long hash, short value) {
        int v = value & 0xffff;
        hash ^= v & 0xff;
        hash *= 0x100000001b3L;
        hash ^= (v >>> 8) & 0xff;
        hash *= 0x100000001b3L;
        return hash;
    }
    public static void main(String[] args) {
        short[] weights = new short[768 * 1024];
        for (int i = 0; i < weights.length; i++) weights[i] = (short) next();
        int[][] shapes = {{1,0},{1,1},{1,2},{2,2}};
        long hash = 0xcbf29ce484222325L;
        int comparisons = 0;
        for (int perspective = 0; perspective < 2; perspective++)
            for (int mirror = 0; mirror < 2; mirror++)
                for (int[] shape : shapes)
                    for (int trial = 0; trial < 12; trial++) {
                        Accumulator prev = new Accumulator(1024);
                        Accumulator curr = new Accumulator(1024);
                        short[] selected = perspective == 0 ? prev.whiteFeatures : prev.blackFeatures;
                        for (int i = 0; i < 1024; i++) selected[i] = (short) next();
                        prev.mirrored[0] = mirror != 0;
                        prev.mirrored[1] = mirror != 0;
                        curr.copyFrom(prev);
                        AccumulatorUpdate update = new AccumulatorUpdate();
                        for (int i = 0; i < shape[0]; i++)
                            update.pushAdd(new Feature(Piece.values()[i % 6], Integer.remainderUnsigned(next(), 64), (next() & 1) == 0));
                        for (int i = 0; i < shape[1]; i++)
                            update.pushSub(new Feature(Piece.values()[Integer.remainderUnsigned(next(), 6)], Integer.remainderUnsigned(next(), 64), (next() & 1) == 0));
                        curr.apply(prev, update, weights, weights);
                        short[] result = perspective == 0 ? curr.whiteFeatures : curr.blackFeatures;
                        for (short v : result) hash = hashShort(hash, v);
                        comparisons++;
                    }
        System.out.printf("JAVA_FUSED %d %016x%n", comparisons, hash);
    }
}
