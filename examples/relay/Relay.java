// The relay's Java leg (relay.py): a stream, distinct().

import java.util.Arrays;
import java.util.function.BiFunction;
import java.util.stream.Collectors;

import ugly.Foreign;


public class Relay {
	// make(nextLeg) is this leg: it changes the text and hands it on itself.
	// The C# leg arrives as a BiFunction, and this lambda goes back out as a callable.
	public static BiFunction<Object, Object, Object> make(BiFunction<Object, Object, Object> nextLeg){
		return (s, log) -> {
			String t = Arrays.stream(((String)s).split(" ")).distinct().collect(Collectors.joining(" "));
			((Foreign)log).invoke("append", "stream().distinct()\t" + t);
			return nextLeg.apply(t, log);
		};
	}
}
