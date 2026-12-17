import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.movegen.MoveGenerator;
import com.kelseyde.calvin.utils.notation.FEN;
import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Oracle for the public UCI FEN output, which delegates to Java FEN.fromBoard(). */
public final class JavaFenRoundTripParityDriver {
    public static void main(String[] args) throws Exception {
        MoveGenerator generator = new MoveGenerator();
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = reader.readLine()) != null) {
                int first = line.indexOf('|'), second = line.indexOf('|', first + 1);
                if (first < 1 || second < 0) throw new IllegalArgumentException("bad row: " + line);
                String id = line.substring(0, first), fen = line.substring(first + 1, second);
                var board = FEN.parse(fen).toBoard();
                String moves = line.substring(second + 1).trim();
                if (!moves.isEmpty()) for (String token : moves.split("\\s+")) {
                    var legal = generator.generateMoves(board);
                    Move move = legal.stream().filter(m -> Move.toUCI(m).equals(token)).findFirst().orElse(null);
                    if (move == null || !board.makeMove(move)) { System.out.println(id + "|ILLEGAL"); break; }
                }
                System.out.println(id + "|" + FEN.fromBoard(board));
            }
        }
    }
}
