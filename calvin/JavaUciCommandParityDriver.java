package com.kelseyde.calvin.uci;

/** Emits source-derived UCICommand parser expectations for the native regression. */
public final class JavaUciCommandParityDriver {
    public static void main(String[] args) {
        UCICommand upper = UCICommand.parse("IsReady");
        System.out.println("dispatch=" + upper.type());

        UCICommand malformedInt = UCICommand.parse("go depth 12abc");
        System.out.println("malformed-int=" + malformedInt.getInt("depth", -9, false));

        UCICommand signedInt = UCICommand.parse("go depth +12");
        System.out.println("signed-int=" + signedInt.getInt("depth", -9, false));

        UCICommand noPerft = UCICommand.parse("go perft 0");
        System.out.println("zero-perft=" + UCICommand.GoCommand.parse(noPerft).isPerft());

        UCICommand perft = UCICommand.parse("go perft 2");
        System.out.println("positive-perft=" + UCICommand.GoCommand.parse(perft).isPerft());

        UCICommand independentLabels = UCICommand.parse("go depth wtime 1500 btime 1000");
        UCICommand.GoCommand independentGo = UCICommand.GoCommand.parse(independentLabels);
        System.out.println("independent-depth=" + independentGo.depth());
        System.out.println("independent-time-control=" + independentGo.isTimeAndInc());

        UCICommand oneIsNotTrue = UCICommand.parse("setoption name Ponder value 1");
        System.out.println("boolean-one=" + oneIsNotTrue.getBool("value", false, true));

        UCICommand trueUpper = UCICommand.parse("setoption name Ponder value TRUE");
        System.out.println("boolean-true-upper=" + trueUpper.getBool("value", false, true));

        UCICommand startposWins = UCICommand.parse("position fen 8/8/8/8/8/8/8/K6k w - - 0 1 startpos");
        System.out.println("position-startpos-precedence=" + UCICommand.PositionCommand.parse(startposWins).fen());

        UCICommand repeatedSpaces = UCICommand.parse("go  depth 12");
        System.out.println("interior-empty-token=" + repeatedSpaces.args().length + ":" + repeatedSpaces.args()[1].isEmpty());
        System.out.println("label-after-empty-token=" + repeatedSpaces.getInt("depth", -9, false));

        UCICommand emptyValue = UCICommand.parse("go depth  12");
        System.out.println("empty-label-value=" + emptyValue.getInt("depth", -9, false));

        UCICommand embeddedTab = UCICommand.parse("go\tdepth 12");
        System.out.println("embedded-tab-dispatch=" + embeddedTab.type());

        UCICommand trimmedControl = UCICommand.parse("\tisready\t");
        System.out.println("trimmed-control-dispatch=" + trimmedControl.type());
    }
}
