package com.kelseyde.calvin.evaluation;

import com.kelseyde.calvin.board.*;
import com.kelseyde.calvin.utils.notation.FEN;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.movegen.MoveGenerator;
import java.lang.reflect.Field;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

public final class JavaMoveExecutionParityDriver {
    private static Field currentField, stackField, whiteField, blackField;
    static {
        try {
            currentField = NNUE.class.getDeclaredField("current"); currentField.setAccessible(true);
            stackField = NNUE.class.getDeclaredField("accumulatorStack"); stackField.setAccessible(true);
            whiteField = Accumulator.class.getDeclaredField("whiteFeatures"); whiteField.setAccessible(true);
            blackField = Accumulator.class.getDeclaredField("blackFeatures"); blackField.setAccessible(true);
        } catch (Exception e) { throw new RuntimeException(e); }
    }
    private static short[][] vectors(NNUE n) throws Exception {
        int current = currentField.getInt(n);
        Accumulator[] stack = (Accumulator[]) stackField.get(n);
        Accumulator a = stack[current];
        return new short[][] {(short[])whiteField.get(a), (short[])blackField.get(a)};
    }
    private static void equal(NNUE a, NNUE b, String label) throws Exception {
        short[][] x=vectors(a), y=vectors(b);
        if (!Arrays.equals(x[0],y[0]) || !Arrays.equals(x[1],y[1]))
            throw new AssertionError(label+" accumulator differs from fresh full refresh");
    }
    private static void run(String name, String fen, String uci, int flag, boolean chess960) throws Exception {
        UCI.Options.chess960=chess960;
        Board board=FEN.parse(fen).toBoard();
        Move move=Move.fromUCI(uci,flag);
        NNUE incremental=new NNUE(board);
        incremental.makeMove(board,move); // Java ordering: evaluator update before board mutation.
        if (!board.makeMove(move)) throw new AssertionError(name+" board move rejected");
        equal(incremental,new NNUE(board),name+" after make");
        incremental.unmakeMove();
        board.unmakeMove();
        equal(incremental,new NNUE(board),name+" after undo");
        System.out.println("MOVE_EXEC "+name+" PASS");
    }
    private static int runSequence(String name, String fen, boolean chess960, int maxPlies,
                                   long seed) throws Exception {
        UCI.Options.chess960 = chess960;
        Board board = FEN.parse(fen).toBoard();
        NNUE incremental = new NNUE(board);
        MoveGenerator generator = new MoveGenerator();
        Random random = new Random(seed);
        List<Move> played = new java.util.ArrayList<>();
        int checked = 0;

        for (int ply = 0; ply < maxPlies; ply++) {
            List<Move> legal = generator.generateMoves(board);
            if (legal.isEmpty()) break;
            Move move = legal.get(random.nextInt(legal.size()));
            incremental.makeMove(board, move); // Must precede board mutation.
            if (!board.makeMove(move)) throw new AssertionError(name + " rejected generated legal move");
            equal(incremental, new NNUE(board), name + " incremental ply " + (ply + 1)
                    + " move " + Move.toUCI(move));
            int incrementalEval = incremental.evaluate();
            int rebuiltEval = new NNUE(board).evaluate();
            if (incrementalEval != rebuiltEval) {
                throw new AssertionError(name + " evaluation mismatch at ply " + (ply + 1)
                        + " move " + Move.toUCI(move) + ": " + incrementalEval + " != " + rebuiltEval);
            }
            played.add(move);
            checked++;
        }

        for (int i = played.size() - 1; i >= 0; i--) {
            incremental.unmakeMove();
            board.unmakeMove();
            equal(incremental, new NNUE(board), name + " undo " + (played.size() - i));
            int incrementalEval = incremental.evaluate();
            int rebuiltEval = new NNUE(board).evaluate();
            if (incrementalEval != rebuiltEval) {
                throw new AssertionError(name + " evaluation mismatch during undo at step "
                        + (played.size() - i));
            }
        }
        System.out.println("JAVA_MOVE_SEQUENCE " + name + " PASS plies=" + checked
                + " undos=" + played.size());
        return checked;
    }

    public static void main(String[] args) throws Exception {
        run("quiet","4k3/8/8/8/8/8/4P3/4K3 w - - 0 1","e2e3",Move.NO_FLAG,false);
        run("capture","4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1","e4d5",Move.NO_FLAG,false);
        run("en-passant","4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1","e5d6",Move.EN_PASSANT_FLAG,false);
        run("promotion","4k3/P7/8/8/8/8/8/4K3 w - - 0 1","a7a8q",Move.PROMOTE_TO_QUEEN_FLAG,false);
        run("promotion-capture","1r2k3/P7/8/8/8/8/8/4K3 w - - 0 1","a7b8q",Move.PROMOTE_TO_QUEEN_FLAG,false);
        run("standard-castle","4k3/8/8/8/8/8/8/4K2R w K - 0 1","e1g1",Move.CASTLE_FLAG,false);
        run("chess960-castle","4k3/8/8/8/8/8/8/4K2R w H - 0 1","e1h1",Move.CASTLE_FLAG,true);
        run("king-bucket-mirror","4k3/8/8/8/8/8/8/K7 w - - 0 1","a1e1",Move.NO_FLAG,false);
        System.out.println("JAVA_MOVE_EXEC_TOTAL 8");

        int total = 0;
        total += runSequence("startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false, 120, 0x741001L);
        total += runSequence("kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", false, 100, 0x741002L);
        total += runSequence("pawn-endgame", "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1", false, 80, 0x741003L);
        total += runSequence("promotion-race", "4k3/P7/8/8/8/8/7p/4K3 w - - 0 1", false, 48, 0x741004L);
        total += runSequence("chess960", "4k3/8/8/8/8/8/8/5KR1 w G - 0 1", true, 48, 0x741005L);
        System.out.println("JAVA_MOVE_SEQUENCE_TOTAL plies=" + total);
    }
}
