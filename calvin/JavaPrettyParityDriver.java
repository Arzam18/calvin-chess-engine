import com.kelseyde.calvin.board.Move;
import com.kelseyde.calvin.uci.Pretty;
import com.kelseyde.calvin.uci.UCI;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Base64;
import java.util.ArrayList;
import java.util.List;

/** Java source oracle for ANSI Pretty search-info rendering. */
public final class JavaPrettyParityDriver {
    private JavaPrettyParityDriver() {}

    public static void main(String[] args) throws Exception {
        try (BufferedReader in = new BufferedReader(new InputStreamReader(System.in))) {
            String line;
            while ((line = in.readLine()) != null) {
                if (line.isBlank()) continue;
                if (line.equals("BANNER")) {
                    System.out.println("BANNER " + Base64.getEncoder().encodeToString(Pretty.BANNER.getBytes(StandardCharsets.UTF_8)));
                    continue;
                }
                if (line.equals("ENGINE_INFO")) {
                    UCI.Options.pretty = true;
                    System.out.println("PRETTY_ENGINE_INFO_BEGIN");
                    Pretty.printEngineInfo();
                    System.out.println("PRETTY_ENGINE_INFO_END");
                    continue;
                }
                String[] fields = line.split("\\|", -1);
                if (fields.length != 8) throw new IllegalArgumentException("expected depth|seldepth|score|time|nodes|nps|hashfull|uci-pv: " + line);
                int depth = Integer.parseInt(fields[0]);
                int seldepth = Integer.parseInt(fields[1]);
                int score = Integer.parseInt(fields[2]);
                long time = Long.parseLong(fields[3]);
                int nodes = Integer.parseInt(fields[4]);
                long nps = Long.parseLong(fields[5]);
                float hashfull = Float.parseFloat(fields[6]);
                List<Move> pv = new ArrayList<>();
                if (!fields[7].isEmpty()) {
                    for (String uci : fields[7].split(",")) pv.add(Move.fromUCI(uci));
                }
                Pretty.writeSearchInfo(depth, seldepth, score, time, nodes, nps, hashfull, pv);
            }
        }
    }
}
