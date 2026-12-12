"""MDL3 重写后的游戏内桥离线验证（LuaJIT 2.1 + 假 ffi/假内存/假 ctx）。

验的是"重写后仍然对"的东西：
  * mod.lua / entry.lua 两条入口装载同一套模块（本地文件夹 / addon 资源两种形态）
  * safe 档真的什么都不做（0 次虚拟内存查询、0 个包）
  * mock 源把 state 报文写到文件广播，Python 侧解析路径认它
  * direct 源在假 game.dll 映像上定位本地玩家、读 HP/肢体/阵亡，发 UDP
  * 配置钳制、采样限频、JSON 编码
"""

from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path

try:
    import lupa.luajit21 as lj

    LUPA_OK = True
except Exception:  # pragma: no cover
    LUPA_OK = False

ROOT = Path(__file__).resolve().parents[1]
ADDON = ROOT / "addon"
FAKE = ROOT / "tests" / "lua" / "fake_game.lua"

BOOTSTRAP = r"""
NOW = 0
os.clock = function() return NOW end

function make_ctx(dir, settings)
    local logs = {}
    local ctx = { dir = dir, settings = settings }
    ctx.log = function(text) logs[#logs + 1] = tostring(text) end
    return ctx, logs
end

function load_mod(dir, settings)
    local f = assert(io.open(dir .. '/mod.lua', 'rb'))
    local src = f:read('*a'); f:close()
    local chunk = assert(loadstring(src, '@mod.lua'))
    local ctx, logs = make_ctx(dir, settings)
    CTX_LOGS = logs
    return chunk(ctx)
end

function tick(mod, n, dt)
    dt = dt or 0.05
    for _ = 1, (n or 1) do
        NOW = NOW + dt
        if mod.on_update then mod.on_update(nil, dt) end
    end
end

function sent_count() return #FAKE_SENT end
function sent(i) return FAKE_SENT[i] end
function last_sent() return FAKE_SENT[#FAKE_SENT] end

function load_mod_ctxread(dir)
    -- 模拟 MDL3 原生宿主：没有 ffi，但 ctx 提供 read/module
    package.loaded.ffi = nil
    local real_require = require
    function require(name)
        if name == 'ffi' then error('ffi unavailable (test host)') end
        return real_require(name)
    end
    local ctx = {
        dir = dir,
        log = function(t) end,
        read = function(addr, n) return peek(addr, n) end,
        module = function(name) if name == 'game.dll' then return FAKE_BASE end end,
    }
    local f = assert(io.open(dir .. '/mod.lua', 'rb'))
    local src = f:read('*a'); f:close()
    local chunk = assert(loadstring(src, '@mod.lua'))
    return chunk(ctx)
end

function require_shim(addon_dir)
    local real = require
    function require(name)
        local rel = name:match('^mods/hd2coyote/hd2_coyote/(.+)$')
        if not rel then return real(name) end
        local cached = package.loaded[name]
        if cached ~= nil then return cached end
        local dir, leaf = rel:match('^(.-)_(.+)$')
        local path
        if dir then
            path = addon_dir .. '/' .. dir .. '/' .. leaf .. '.lua'
        else
            path = addon_dir .. '/' .. rel .. '.lua'
        end
        local f = assert(io.open(path, 'rb'), 'no module ' .. path)
        local src = f:read('*a'); f:close()
        local chunk = assert(loadstring(src, '@' .. name))
        local value = chunk()
        package.loaded[name] = value
        return value
    end
end

function load_entry(dir)
    local f = assert(io.open(dir .. '/entry.lua', 'rb'))
    local src = f:read('*a'); f:close()
    local chunk = assert(loadstring(src, '@entry.lua'))
    chunk()
    return _G.update
end

-- 独立装载一个 core 模块（不经 bridge），用于单测
function load_module(dir, rel, env)
    local f = assert(io.open(dir .. '/' .. rel .. '.lua', 'rb'))
    local src = f:read('*a'); f:close()
    local chunk = assert(loadstring(src, '@' .. rel))
    return chunk()(env)
end
"""


@unittest.skipUnless(LUPA_OK, "需要 lupa（LuaJIT）")
class TestMdl3Bridge(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self._old = os.environ.get("HD2COYOTE_DIR")
        os.environ["HD2COYOTE_DIR"] = str(self.dir)
        self.rt = lj.LuaRuntime()
        self.rt.execute(FAKE.read_text(encoding="utf-8"))
        self.rt.execute(BOOTSTRAP)
        self.addon_dir = str(ADDON).replace("\\", "/")
        self.rt.globals().ADDON_DIR = self.addon_dir

    def tearDown(self) -> None:
        if self._old is None:
            os.environ.pop("HD2COYOTE_DIR", None)
        else:
            os.environ["HD2COYOTE_DIR"] = self._old
        self.tmp.cleanup()

    # ---------------------------------------------------------------- 工具
    @staticmethod
    def lua_value(value) -> str:
        if isinstance(value, bool):
            return "true" if value else "false"
        if isinstance(value, (int, float)):
            return repr(value)
        return json.dumps(str(value))

    def write_config(self, **values) -> None:
        body = "return { config = { " + ", ".join(
            f"{k} = {self.lua_value(v)}" for k, v in values.items()) + " } }\n"
        (self.dir / "bridge_config.lua").write_text(body, encoding="utf-8")

    def load_mod(self):
        self.rt.execute(f"mod = load_mod('{self.addon_dir}')")
        return self.rt.globals().mod

    def tick(self, n: int, dt: float = 0.05) -> None:
        self.rt.globals().mod = self.rt.globals().mod
        self.rt.execute(f"tick(mod, {n}, {dt})")

    def sent(self) -> list[dict]:
        out = []
        for i in range(1, int(self.rt.eval("sent_count()")) + 1):
            raw = self.rt.eval(f"sent({i})")
            if raw:
                out.append(json.loads(raw))
        return out

    # ---------------------------------------------------------------- 用例
    def test_safe_mode_touches_nothing(self) -> None:
        self.write_config(mode="safe")
        self.load_mod()
        self.tick(20)
        self.assertEqual(self.rt.eval("sent_count()"), 0)
        self.assertEqual(self.rt.eval("FAKE_VQ_CALLS"), 0)
        self.assertFalse((self.dir / "bridge_state.json").exists())

    def test_mock_file_transport_writes_state(self) -> None:
        self.write_config(mode="live", mock=True, transport="file", interval=0.05)
        self.load_mod()
        self.tick(30)
        path = self.dir / "bridge_state.json"
        self.assertTrue(path.exists(), "文件广播没有落盘")
        packet = json.loads(path.read_text(encoding="utf-8").strip())
        self.assertEqual(packet["v"], 1)
        self.assertEqual(packet["ev"], "state")
        self.assertEqual(packet["hp_max"], 100)
        first = packet["hp"]
        self.assertLessEqual(first, 100)
        self.tick(30)
        second = json.loads(path.read_text(encoding="utf-8").strip())["hp"]
        self.assertLess(second, first, "mock 源应当持续掉血")
        self.assertEqual(len(packet["limbs"]), 6)

    def test_direct_source_reads_fake_game(self) -> None:
        self.rt.execute("seed_current_game(62, 3, 0)")
        self.write_config(mode="live", transport="udp", interval=0.05)
        self.load_mod()
        packet = None
        for _ in range(40):
            self.tick(1)
            states = [p for p in self.sent() if p.get("ev") == "state"]
            if states:
                packet = states[-1]
                break
        self.assertIsNotNone(packet, "direct 源没有产出 state 报文")
        self.assertEqual(packet["hp"], 62)
        self.assertEqual(packet["hp_max"], 100)
        self.assertEqual(packet["limbs"], [1, 1, 0, 0, 0, 0])
        self.assertEqual(packet["dead"], 0)
        self.assertEqual(self.rt.eval("FAKE_MODULE_NAME"), "game.dll")

    def test_ctx_read_path_without_ffi(self) -> None:
        """MDL3 原生 ctx.read/ctx.module：没有 ffi 也要能读。"""
        self.rt.execute("seed_current_game(37, 0, 0)")
        # 没有 ffi 就发不了 UDP —— 这正是文件广播存在的理由
        self.write_config(mode="live", transport="file", interval=0.05)
        self.rt.execute(f"mod = load_mod_ctxread('{self.addon_dir}')")
        packet = None
        path = self.dir / "bridge_state.json"
        for _ in range(20):
            self.tick(1)
            if path.exists():
                try:
                    candidate = json.loads(path.read_text(encoding="utf-8").strip())
                except ValueError:
                    continue
                if candidate.get("ev") == "state":
                    packet = candidate
                    break
        self.assertIsNotNone(packet, "ctx.read 路径没有产出状态")
        self.assertEqual(packet["hp"], 37)
        self.assertEqual(packet["hp_max"], 100)
        self.assertGreater(self.rt.eval("FAKE_PEEK_CALLS"), 0)
        self.assertTrue(self.rt.eval("package.loaded.ffi == nil"), "测试前提：ffi 必须不可用")

    def test_hello_and_state_share_protocol_version(self) -> None:
        self.write_config(mode="live", mock=True, transport="udp", interval=0.05)
        self.load_mod()
        self.tick(6)
        packets = self.sent()
        self.assertTrue(packets)
        self.assertTrue(all(p["v"] == 1 for p in packets))
        self.assertEqual(packets[0]["ev"], "hello")
        self.assertTrue(any(p["ev"] == "state" for p in packets))

    def test_enabled_false_sends_heartbeat_but_no_state(self) -> None:
        """MDL3 选项里的「启用状态上报」必须真的生效（旧版靠 CONFIG.enabled 这道闸）。"""
        self.write_config(mode="live", mock=True, transport="udp", interval=0.05, enabled=False)
        self.load_mod()
        self.tick(10)
        packets = self.sent()
        self.assertTrue(packets, "关掉上报后仍应有心跳")
        self.assertFalse(any(p.get("ev") == "state" for p in packets),
                         "enabled=false 时不应发送状态")

    def test_config_clamps_bad_values(self) -> None:
        self.write_config(mode="bogus", port=0, interval=999, transport="carrier-pigeon")
        self.rt.execute("MOD = load_module(ADDON_DIR, 'core/config', {})")
        self.rt.execute("MOD.init(nil)")
        self.assertEqual(self.rt.eval("MOD.get('mode')"), "safe")
        self.assertEqual(self.rt.eval("MOD.get('port')"), 1)
        self.assertEqual(self.rt.eval("MOD.get('interval')"), 5.0)
        self.assertEqual(self.rt.eval("MOD.get('transport')"), "auto")

    def test_rate_limit_respects_interval(self) -> None:
        self.write_config(mode="live", mock=True, transport="udp", interval=0.2)
        self.load_mod()
        self.tick(20)  # 20 × 50ms = 1s
        states = [p for p in self.sent() if p.get("ev") == "state"]
        self.assertLessEqual(len(states), 6, "采样频率没有被 interval 限制")
        self.assertGreaterEqual(len(states), 1)

    def test_entry_loads_via_addon_resources(self) -> None:
        self.write_config(mode="live", mock=True, transport="udp", interval=0.05)
        self.rt.execute(f"require_shim('{self.addon_dir}')")
        self.rt.execute(f"upd = load_entry('{self.addon_dir}')")
        self.assertTrue(self.rt.eval("type(upd) == 'function'"), "entry 没有接管 _G.update")
        for _ in range(10):
            self.rt.execute("NOW = NOW + 0.05; upd(0.05)")
        packets = self.sent()
        self.assertTrue(packets, "addon 形态没有发出任何报文")
        self.assertTrue(any(p.get("ev") == "state" for p in packets))

    def test_json_encoder_is_valid_json(self) -> None:
        self.rt.execute("JSON = load_module(ADDON_DIR, 'core/json', {})")
        raw = self.rt.eval("""JSON.encode({
            {'v', 1}, {'ev','state'}, {'t', 12.5}, {'hp', 62},
            {'limbs', {1,1,0,0,0,0}}, {'dead', false}, {'note', 'a"b'},
        })""")
        packet = json.loads(raw)
        self.assertEqual(packet["v"], 1)
        self.assertEqual(packet["limbs"], [1, 1, 0, 0, 0, 0])
        self.assertIs(packet["dead"], False)
        self.assertEqual(packet["note"], 'a"b')

    def test_hd2data_v075_zones_events_and_buffs_rate(self) -> None:
        """HD2 Data Hub 0.7.5：D.zones 肢体映射、entity_zone_damaged 瞬时断肢与 D.set_rate('buffs', 30)。"""
        self.rt.execute(r"""
            RATE_CALLS = {}
            EVENT_CBS = {}
            UNSUB_COUNT = 0
            ZONES_CALLS = 0
            CURRENT_ENTITY = 101
            HUB_READY = true
            CURRENT_ZONES = {
                { index = 0, name = 'head', health = 85, max = 85, destroyed = false },
                { index = 1, name = 'torso', health = 0, max = 60, destroyed = true },
                { index = 2, name = 'left_arm', health = 0, max = 35, destroyed = false },
                { index = 3, name = 'zone_deadbeef', health = 0, max = 35, destroyed = true },
                { index = 4, name = 'cape', health = 0, max = 10, destroyed = true },
                { index = 5, name = 'right_leg', health = 0, max = 45, destroyed = true },
            }
            _G.HD2Data = {
                version = '0.7.5',
                ready = function() return HUB_READY end,
                state = function() return HUB_READY and 'ready' or 'linking', nil end,
                build = function() return { build = '2026-12-11', status = 'supported' } end,
                mission = function() return { in_mission = true, epoch = 1, now = NOW } end,
                events = function()
                    return { 'mission_started', 'entity_damaged', 'entity_zone_damaged', 'entity_died' }
                end,
                on = function(name, cb, opts)
                    EVENT_CBS[name] = cb
                    return { unsubscribe = function() UNSUB_COUNT = UNSUB_COUNT + 1; EVENT_CBS[name] = nil end }
                end,
                set_rate = function(feature, hz, owner)
                    RATE_CALLS[#RATE_CALLS + 1] = { feature = feature, hz = hz, owner = owner }
                    return true
                end,
                player = function()
                    return { entity = CURRENT_ENTITY, health = 72, health_max = 100, life = 'alive', alive = true }
                end,
                buffs = function()
                    return { players = { { is_local = true, effects = { { label = 'bleed' }, { label = 'fire' } } } } }
                end,
                zones = function(entity_id)
                    ZONES_CALLS = ZONES_CALLS + 1
                    -- 模拟首帧租约返回 nil
                    if ZONES_CALLS == 1 then return nil end
                    if entity_id == CURRENT_ENTITY then return CURRENT_ZONES end
                    return nil
                end,
            }
            SRC = load_module(ADDON_DIR, 'sources/hd2data', { NAME = 'mods/hd2coyote/hd2_coyote' })
            SRC.setup()
        """)
        ok = self.rt.eval("SRC.available()")
        self.assertTrue(ok)

        # 首帧：D.zones 返回 nil，但 D.set_rate('buffs', 30) 应已生效
        self.rt.execute("ST1 = SRC.read_state()")
        self.assertEqual(self.rt.eval("ST1.hp"), 72)
        self.assertEqual([self.rt.eval(f"ST1.limbs[{i}]") for i in range(1, 7)], [0, 0, 0, 0, 0, 0])
        self.assertEqual(self.rt.eval("ST1.bleeding"), 1)
        self.assertEqual(self.rt.eval("#RATE_CALLS"), 1)
        self.assertEqual(self.rt.eval("RATE_CALLS[1].feature"), "buffs")
        self.assertEqual(self.rt.eval("RATE_CALLS[1].hz"), 30)

        # 第二帧：读取 D.zones：torso(2)=1, left_arm(3) destroyed=false 应为 0,
        # zone_deadbeef(idx 3 -> slot 4)=1, cape(非肢体名)=忽略, right_leg(6)=1
        self.rt.execute("ST2 = SRC.read_state()")
        self.assertEqual([self.rt.eval(f"ST2.limbs[{i}]") for i in range(1, 7)], [0, 1, 0, 1, 0, 1])
        self.assertEqual(self.rt.eval("#RATE_CALLS"), 1, "buffs 刷新率不应每帧重复设置")
        self.assertIn("zones", self.rt.eval("SRC.describe()"))
        self.assertIn("buffs@30Hz", self.rt.eval("SRC.describe()"))

        # 瞬时 entity_zone_damaged：左腿打断后立刻打针恢复，下一次 read_state 仍应捕获到 slot 5
        self.rt.execute(r"""
            CURRENT_ZONES = {}
            EVENT_CBS.entity_zone_damaged({
                avatar = true,
                entity_id = 101,
                zones = { { index = 4, name = 'left_leg', destroyed = true } },
            })
            ST3 = SRC.read_state()
        """)
        self.assertEqual([self.rt.eval(f"ST3.limbs[{i}]") for i in range(1, 7)], [0, 0, 0, 0, 1, 0])

        # 换新化身（增援重生）时，旧化身的待消费断肢事件应被清空
        self.rt.execute(r"""
            EVENT_CBS.entity_damaged({
                avatar = true,
                entity_id = 101,
                damage = 25,
                zones = { { index = 0, name = 'head', destroyed = true } },
            })
            CURRENT_ENTITY = 202
            ST4 = SRC.read_state()
        """)
        self.assertEqual([self.rt.eval(f"ST4.limbs[{i}]") for i in range(1, 7)], [0, 0, 0, 0, 0, 0])

        # shutdown 时应退订事件并撤销 buffs 刷新率（hz = nil）
        self.rt.execute("SRC.shutdown()")
        self.assertEqual(self.rt.eval("#RATE_CALLS"), 2)
        self.assertEqual(self.rt.eval("RATE_CALLS[2].feature"), "buffs")
        self.assertIsNone(self.rt.eval("RATE_CALLS[2].hz"))
        self.assertGreaterEqual(self.rt.eval("UNSUB_COUNT"), 4)

    def test_hd2data_v060_backward_compat(self) -> None:
        """HD2 Data Hub 0.6.0（无 D.zones / D.set_rate / entity_zone_damaged）应平滑降级。"""
        self.rt.execute(r"""
            SUBSCRIBED_EVENTS = {}
            _G.HD2Data = {
                version = '0.6.0',
                ready = function() return true end,
                state = function() return 'ready', nil end,
                build = function() return { build = '2026-11-10', status = 'supported' } end,
                mission = function() return { in_mission = true, epoch = 1, now = NOW } end,
                events = function() return { 'mission_started', 'entity_damaged', 'entity_died' } end,
                on = function(name, cb, opts)
                    SUBSCRIBED_EVENTS[name] = true
                    return { unsubscribe = function() end }
                end,
                player = function()
                    return { entity = 77, health = 90, health_max = 100, life = 'alive', alive = true }
                end,
                buffs = function()
                    return { players = { { is_local = true, effects = {} } } }
                end,
            }
            SRC60 = load_module(ADDON_DIR, 'sources/hd2data', { NAME = 'mods/hd2coyote/hd2_coyote' })
            SRC60.setup()
        """)
        self.assertTrue(self.rt.eval("SRC60.available()"))
        self.rt.execute("ST60 = SRC60.read_state()")
        self.assertEqual(self.rt.eval("ST60.hp"), 90)
        self.assertEqual([self.rt.eval(f"ST60.limbs[{i}]") for i in range(1, 7)], [0, 0, 0, 0, 0, 0])
        self.assertFalse(bool(self.rt.eval("SUBSCRIBED_EVENTS.entity_zone_damaged")))
        self.rt.execute("SRC60.shutdown()")

    def test_delayed_hd2data_mount_triggers_after_2s(self) -> None:
        """HD2Data 晚于 mod 加载时，2 秒后延迟自动挂载必须触发并开始产出状态。"""
        self.write_config(mode="live", source="hd2data", transport="file", interval=0.05)
        self.rt.execute("_G.HD2Data = nil")
        self.load_mod()
        # 初期无 HD2Data，不应产出 state
        self.tick(5, dt=0.05)
        path = self.dir / "bridge_state.json"
        if path.exists():
            self.assertNotEqual(json.loads(path.read_text(encoding="utf-8").strip()).get("ev"), "state")

        # 2.5 秒后 HD2Data 就绪，继续 tick 必须延迟挂载成功
        self.rt.execute(r"""
            _G.HD2Data = {
                version = '0.7.5',
                ready = function() return true end,
                state = function() return 'ready', nil end,
                build = function() return { build = '2026-12-11', status = 'supported' } end,
                mission = function() return { in_mission = true, epoch = 1, now = NOW } end,
                events = function() return { 'mission_started', 'entity_damaged', 'entity_zone_damaged', 'entity_died' } end,
                on = function() return { unsubscribe = function() end } end,
                player = function() return { entity = 88, health = 65, health_max = 100, life = 'alive', alive = true } end,
                buffs = function() return { players = {} } end,
                zones = function() return {} end,
            }
            NOW = NOW + 2.5
        """)
        self.tick(5, dt=0.05)
        self.assertTrue(path.exists())
        pkt = json.loads(path.read_text(encoding="utf-8").strip())
        self.assertEqual(pkt["ev"], "state")
        self.assertEqual(pkt["hp"], 65)

    def test_mdl3_default_settings_do_not_override_file_and_on_setting_works(self) -> None:
        """bridge_config.lua 的 live 配置不得被 MDL3 菜单默认值 safe 覆盖，且 on_setting 实时生效。"""
        self.write_config(mode="live", mock=True, transport="udp", interval=0.05)
        self.rt.execute(f"mod = load_mod('{self.addon_dir}', {{ mode = 'safe', enabled = true }})")
        self.tick(10, dt=0.05)
        states_before = [p for p in self.sent() if p.get("ev") == "state"]
        self.assertGreater(len(states_before), 0, "bridge_config.lua 的 live 不应被默认 safe 覆盖")

        # 游戏内 on_setting 关闭 enabled 后，不再发新 state
        self.rt.execute("mod.on_setting(nil, 'enabled', false)")
        count_before = len([p for p in self.sent() if p.get("ev") == "state"])
        self.tick(10, dt=0.05)
        count_after = len([p for p in self.sent() if p.get("ev") == "state"])
        self.assertEqual(count_after, count_before, "on_setting(enabled=false) 必须立即停止状态上报")

    def test_bridge_config_lua_is_sandboxed(self) -> None:
        """bridge_config.lua 在空环境沙箱执行，无法访问 _G / os 等全局。"""
        (self.dir / "bridge_config.lua").write_text(
            "PWNED = (os ~= nil); return { config = { mode = 'live' } }\n",
            encoding="utf-8",
        )
        self.rt.execute("PWNED = nil; CFG = load_module(ADDON_DIR, 'core/config', {}); CFG.init(nil)")
        self.assertIsNone(self.rt.eval("PWNED"), "沙箱内不得写入外部全局 _G")
        self.assertEqual(self.rt.eval("CFG.get('mode')"), "live")


if __name__ == "__main__":
    unittest.main()
