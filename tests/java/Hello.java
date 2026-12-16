/* Java test for Colibri OS: run with
   java -cp <folder> Hello */
public class Hello {
    public static void main(String[] args) throws Exception {
        System.out.println("Hello World from Java on Colibri OS!");
        System.out.println("Java " + System.getProperty("java.version") + ", " + System.getProperty("os.name")
                + " " + System.getProperty("os.arch") + ", " + Runtime.getRuntime().availableProcessors() + " core(s)");
        long t = System.nanoTime(), sum = 0;
        for (int i = 0; i < 50_000_000; i++) sum += i % 7;          // hot loop: the JIT compiles this
        System.out.println("50 million steps: " + sum + " in " + (System.nanoTime() - t) / 1_000_000 + " ms");
        Thread other = new Thread(() -> System.out.println("Hello from a second Java thread"));
        other.start();
        other.join();
        System.out.println("Done.");
    }
}
