package mcml.agent;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;

/**
 * 极简日志：同时写 stdout 和文件。
 *
 * 不引日志框架的原因：Agent 在 premain 阶段加载，此时游戏的 log4j 还没初始化，
 * 而且我们只关心"什么时候发生了什么"，时间戳比级别重要。
 */
public final class Log {

    private static Writer file;
    private static String targetPath;
    private static int openFailures = 0;
    private static final int MAX_OPEN_FAILURES = 3;
    private static long t0 = System.currentTimeMillis();

    private Log() {
    }

    /**
     * 打开日志文件（**追加**模式）。
     *
     * 追加而不是覆盖，是因为进程里可能有两个 `mcml.agent.Log`（Forge 的 LaunchClassLoader
     * 会再加载一份），两份都会打开同一个文件 —— 用覆盖模式会互相把对方的行擦掉。
     */
    public static synchronized void open(String path) {
        if (path == null || path.isEmpty()) return;
        targetPath = path;
        try {
            File f = new File(path);
            File parent = f.getParentFile();
            if (parent != null && !parent.exists()) {
                parent.mkdirs();
            }
            file = new OutputStreamWriter(new FileOutputStream(f, true), StandardCharsets.UTF_8);
            openFailures = 0;
        } catch (IOException e) {
            openFailures++;
            System.out.println("[mcml-agent] 无法写入日志文件 " + path + ": " + e);
            // 与 introskip-agent 保持一致：主路径不可写时回落到 java.io.tmpdir，防止 Forge 下 stdout 被 log4j 吞掉而失明
            try {
                File fallback = new File(System.getProperty("java.io.tmpdir", "."), "atlas-quickboot.log");
                if (!fallback.getAbsolutePath().equals(new File(path).getAbsolutePath())) {
                    file = new OutputStreamWriter(new FileOutputStream(fallback, true), StandardCharsets.UTF_8);
                    openFailures = 0;
                    System.out.println("[mcml-agent] 已回落日志文件至 " + fallback.getAbsolutePath());
                }
            } catch (IOException ignored) {
            }
        }
    }

    /**
     * 懒打开：野生副本（被 LaunchClassLoader 加载的那份）没有走 premain，
     * 文件句柄是空的，只能从系统属性里取路径自己打开；若首次打开因临时锁失败，最多重试 3 次。
     */
    private static synchronized void ensureOpen() {
        if (file != null || openFailures >= MAX_OPEN_FAILURES) return;
        String p = targetPath != null ? targetPath : System.getProperty("mcml.agent.log", "mcml-agent.log");
        open(p);
    }

    public static synchronized void info(String msg) {
        ensureOpen();
        long elapsed = System.currentTimeMillis() - t0;
        String line = "[mcml-agent] +" + elapsed + "ms " + msg;
        System.out.println(line);
        if (file != null) {
            try {
                // 文件里也带 `[mcml-agent]` 前缀：启动器 tail 它的时候与 stdout 用同一套解析
                file.write(line + "\n");
                file.flush();
            } catch (IOException ignored) {
                // 日志失败不能影响游戏
            }
        }
    }

    public static synchronized void close() {
        if (file != null) {
            try {
                file.close();
            } catch (IOException ignored) {
            }
            file = null;
        }
    }
}
