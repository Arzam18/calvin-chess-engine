import com.kelseyde.calvin.board.Board;
import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.movegen.MoveGenerator.MoveFilter;
import com.kelseyde.calvin.uci.UCI;
import com.kelseyde.calvin.utils.notation.FEN;

import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Emits ordered Java MoveGenerator results for the checked-in parity corpus. */
public final class JavaMovegenOracle {
    public static void main(String[] args) throws Exception {
        MoveGenerator generator = new MoveGenerator();
        try (BufferedReader input = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = input.readLine()) != null) {
                String[] fields = line.split("\\|", 3);
                if (fields.length != 3) throw new IllegalArgumentException("Malformed corpus row: " + line);
                String id = fields[0];
                UCI.Options.chess960 = fields[1].equals("960");
                Board board = FEN.parse(fields[2]).toBoard();
                for (MoveFilter filter : MoveFilter.values()) {
                    var moves = generator.generateMoves(board, filter);
                    StringBuilder output = new StringBuilder(id).append('|').append(filter).append('|');
                    for (int i = 0; i < moves.size(); i++) {
                        if (i > 0) output.append(',');
                        Move move = moves.get(i);
                        output.append(Move.toUCI(move)).append(':').append(move.flag());
                    }
                    System.out.println(output);
                }
            }
        }
    }
}
