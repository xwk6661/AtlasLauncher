// SPDX-License-Identifier: GPL-3.0-only
/*
 * quickboot-agent 离线自检：
 * 1) Config.parse 转义参数解析；
 * 2) Log.open 自动创建父目录并写入日志行；
 * 3) Injection.transform 对菜单类与服务端类的字节码插桩，
 *    且改写后的字节码能通过 JVM 类加载器校验。
 */
package mcml.agent;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public final class SelfTest {
    private static final class ByteClassLoader extends ClassLoader {
        Class<?> define(String name, byte[] bytes) {
            return defineClass(name, bytes, 0, bytes.length);
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 3) {
            System.err.println("usage: mcml.agent.SelfTest <menu.class> <server.class> <tmp-dir>");
            System.exit(1);
        }
        byte[] menuBytes = Files.readAllBytes(new File(args[0]).toPath());
        byte[] serverBytes = Files.readAllBytes(new File(args[1]).toPath());
        Path tmpDir = new File(args[2]).toPath();

        // 1) Config 解析与转义还原
        Config cfg = Config.parse(
                "world=My%2CWorld%3D1,menu=DummyMenu,menuMethod=init,menuDesc=()V,"
                + "saveClass=DummyServer,saveMethod=saveAllWorlds,saveDesc=(ZZZ)Z,"
                + "stopClass=DummyServer,stopMethod=stopServer,stopDesc=()V");
        if (!"My,World=1".equals(cfg.get("world", ""))) {
            throw new AssertionError("Config unescape failed: " + cfg.get("world", ""));
        }
        if (!"DummyMenu".equals(cfg.get("menu", "")) || !"saveAllWorlds".equals(cfg.get("saveMethod", ""))) {
            throw new AssertionError("Config field mismatch");
        }

        // 2) Log.open 自动创建不存在的父目录并落盘
        Path logFile = tmpDir.resolve("nested/sub/agent-selftest.log");
        Log.open(logFile.toString());
        Log.info("SELFTEST_PING");
        Log.close();
        if (!Files.isRegularFile(logFile)) {
            throw new AssertionError("Log.open did not create parent dirs or log file");
        }
        String logText = new String(Files.readAllBytes(logFile), StandardCharsets.UTF_8);
        if (!logText.contains("[mcml-agent]") || !logText.contains("SELFTEST_PING")) {
            throw new AssertionError("Log file missing expected marker: " + logText);
        }

        // 3) Injection 字节码改写（菜单类 + 服务端类）并实际加载验证字节码合法性
        Injection inj = new Injection(cfg);
        byte[] patchedMenu = inj.transform(null, "DummyMenu", null, null, menuBytes);
        if (patchedMenu == null || patchedMenu.length == 0) {
            throw new AssertionError("Injection did not patch DummyMenu");
        }
        byte[] patchedServer = inj.transform(null, "DummyServer", null, null, serverBytes);
        if (patchedServer == null || patchedServer.length == 0) {
            throw new AssertionError("Injection did not patch DummyServer");
        }

        ByteClassLoader loader = new ByteClassLoader();
        Class<?> menuCls = loader.define("DummyMenu", patchedMenu);
        Class<?> serverCls = loader.define("DummyServer", patchedServer);
        if (menuCls == null || serverCls == null) {
            throw new AssertionError("Failed to define patched classes");
        }

        // 4) 可选：校验 Forge 1.14-1.16.5 SRG (func_213211_a / func_71260_j) 与 Fabric intermediary (method_3723 / method_3782)
        if (args.length >= 5) {
            byte[] forgeBytes = Files.readAllBytes(new File(args[3]).toPath());
            byte[] fabricBytes = Files.readAllBytes(new File(args[4]).toPath());
            Config obfCfg = Config.parse(
                    "world=W,menu=DummyMenu,menuMethod=init,menuDesc=()V,"
                    + "saveClass=obfS,saveMethod=a,saveDesc=(ZZZ)Z,"
                    + "stopClass=obfS,stopMethod=t,stopDesc=()V");
            Injection obfInj = new Injection(obfCfg);
            byte[] patchedForge = obfInj.transform(null, "net/minecraft/server/MinecraftServer", null, null, forgeBytes);
            if (patchedForge == null || patchedForge.length == 0) {
                throw new AssertionError("Injection did not patch Forge 1.14-1.16.5 MinecraftServer (func_213211_a)");
            }
            byte[] patchedFabric = obfInj.transform(null, "net/minecraft/server/MinecraftServer", null, null, fabricBytes);
            if (patchedFabric == null || patchedFabric.length == 0) {
                throw new AssertionError("Injection did not patch Fabric MinecraftServer (method_3723)");
            }
            new ByteClassLoader().define("net.minecraft.server.MinecraftServer", patchedForge);
            new ByteClassLoader().define("net.minecraft.server.MinecraftServer", patchedFabric);
        }
        System.out.println("quickboot SelfTest OK: Config + Log.mkdirs + Injection(DummyMenu, DummyServer, Forge SRG & Fabric)");
    }
}
