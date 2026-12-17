import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.utils.Perft;
import com.kelseyde.calvin.utils.notation.FEN;
import com.kelseyde.calvin.uci.UCI;

import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Emits the unchanged Java Perft utility output for FEN/depth input rows. */
public final class JavaPerftParityDriver {
    public static void main(String[] args) throws Exception {
        UCI.Options.output = true;
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = reader.readLine()) != null) {
                int split = line.lastIndexOf('|');
                if (split < 1) throw new IllegalArgumentException("bad corpus row: " + line);
                String fen = line.substring(0, split);
                int depth = Integer.parseInt(line.substring(split + 1));
                Board board = FEN.parse(fen).toBoard();
                new Perft().perft(board, depth);
            }
        }
    }
}
