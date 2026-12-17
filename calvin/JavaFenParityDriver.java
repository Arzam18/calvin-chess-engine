import com.kelseyde.calvin.utils.notation.FEN;
import java.io.BufferedReader;
import java.io.InputStreamReader;

/** Emits the unchanged Java FEN parser's accept/reject result for each corpus row. */
public final class JavaFenParityDriver {
    public static void main(String[] args) throws Exception {
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = reader.readLine()) != null) {
                int split = line.indexOf('|');
                if (split < 1) throw new IllegalArgumentException("bad corpus row: " + line);
                String id = line.substring(0, split);
                String fen = line.substring(split + 1);
                try {
                    FEN.parse(fen);
                    System.out.println(id + "|ACCEPT");
                } catch (RuntimeException ex) {
                    System.out.println(id + "|REJECT");
                }
            }
        }
    }
}
