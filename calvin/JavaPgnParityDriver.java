package com.kelseyde.calvin.utils.notation;

import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.uci.UCI;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Base64;

/** Java-source SAN/Board oracle for chronological PGN move-list serialization. */
public final class JavaPgnParityDriver {
    private JavaPgnParityDriver() {}

    public static void main(String[] args) throws Exception {
        MoveGenerator generator = new MoveGenerator();
        try (BufferedReader in = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = in.readLine()) != null) {
                if (line.isBlank()) continue;
                String[] fields = line.split("\\|", 3);
                if (fields.length != 3) throw new IllegalArgumentException("expected id|fen|comma-separated-uci-moves: " + line);
                UCI.Options.chess960 = false;
                String fen = fields[1];
                Board board = FEN.parse(fen).toBoard();
                StringBuilder pgn = new StringBuilder();
                pgn.append("[Event \"?\"]\n");
                pgn.append("[Site \"?\"]\n");
                pgn.append("[Date \"????.??.??\"]\n");
                pgn.append("[Round \"?\"]\n");
                pgn.append("[White \"?\"]\n");
                pgn.append("[Black \"?\"]\n");
                pgn.append("[Result \"*\"]\n");
                if (!fen.equals(FEN.STARTPOS)) pgn.append("[SetUp \"1\"]\n[FEN \"").append(fen).append("\"]\n");

                String moves = fields[2];
                int moveNumber = FEN.parse(fen).fullMoveNumber();
                String[] ucis = moves.isEmpty() ? new String[0] : moves.split(",");
                for (int ply = 0; ply < ucis.length; ply++) {
                    boolean whiteToMove = board.isWhite();
                    Move selected = null;
                    for (Move candidate : generator.generateMoves(board)) {
                        if (Move.toUCI(candidate).equals(ucis[ply])) {
                            selected = candidate;
                            break;
                        }
                    }
                    if (selected == null) throw new IllegalArgumentException("illegal Java-oracle move " + ucis[ply] + " at ply " + (ply + 1));
                    if (whiteToMove) pgn.append(moveNumber).append(". ");
                    else if (ply == 0) pgn.append(moveNumber).append("... ");
                    pgn.append(SAN.fromMove(selected, board)).append(' ');
                    if (!board.makeMove(selected)) throw new IllegalStateException("Java Board rejected generated legal move " + ucis[ply]);
                    if (!whiteToMove) moveNumber++;
                }
                String encoded = Base64.getEncoder().encodeToString(pgn.toString().getBytes(StandardCharsets.UTF_8));
                System.out.println("PGN " + fields[0] + " " + encoded);
            }
        }
    }
}
