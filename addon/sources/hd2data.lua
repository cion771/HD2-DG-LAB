-- sources/hd2data.lua —— MDL3 3.0.0-dev.47+ 官方 HD2 Data Hub（全局 HD2Data）只读源
-- 规范依据：Zer0TheObserver/MDL3-preview (hd2data_field_reference_v0_6_0.md)
--
-- 设计要点：
--   * 不在顶层缓存 HD2Data（按官方示例 §11：加载顺序不固定，Hub 重启后全局会变）；
--   * 只调用 D.player() 和 D.buffs()，均为纯数据读取，绝不调用游戏自身函数；
--   * 订阅 entity_damaged / entity_died 捕获瞬时伤害与阵亡，关闭时干净退订；
--   * 租约模型：每帧调用 D.player() 续期 3 秒租约；第一帧返回 nil 属于正常等待。
return function(H)
    local M = {
        name = 'hd2data',
        version = nil,
        build_info = nil,
        subscribed = false,
        subs = {},
        last_entity_id = nil,
        pending_damage = 0,
        pending_dead = false,
    }

    local OWNER = H.NAME or 'mods/hd2coyote/hd2_coyote'

    local function get_hub()
        local ok, D = pcall(rawget, _G, 'HD2Data')
        if not ok or type(D) ~= 'table' then
            local ok2, D2 = pcall(function() return _G.HD2Data end)
            if ok2 and type(D2) == 'table' then D = D2 else return nil end
        end
        return D
    end

    local function unsubscribe_all()
        for k, sub in pairs(M.subs) do
            if type(sub) == 'table' and type(sub.unsubscribe) == 'function' then
                pcall(sub.unsubscribe, sub)
            end
            M.subs[k] = nil
        end
        M.subscribed = false
    end

    local function ensure_subscribed(D)
        if M.subscribed or type(D.on) ~= 'function' then return end
        local ok1, sub1 = pcall(D.on, 'entity_damaged', function(e)
            if type(e) ~= 'table' then return end
            if e.avatar and M.last_entity_id and e.entity_id == M.last_entity_id then
                local dmg = tonumber(e.damage) or 0
                if dmg > 0 then M.pending_damage = M.pending_damage + dmg end
                if e.downed then M.pending_dead = false end
            end
        end, { owner = OWNER, id = 'local_damaged' })
        if ok1 and sub1 then M.subs.damaged = sub1 end

        local ok2, sub2 = pcall(D.on, 'entity_died', function(e)
            if type(e) ~= 'table' then return end
            if e.avatar and M.last_entity_id and e.entity_id == M.last_entity_id then
                M.pending_dead = true
            end
        end, { owner = OWNER, id = 'local_died' })
        if ok2 and sub2 then M.subs.died = sub2 end

        local ok3, sub3 = pcall(D.on, 'mission_started', function()
            M.pending_damage = 0
            M.pending_dead = false
        end, { owner = OWNER, id = 'mission_reset' })
        if ok3 and sub3 then M.subs.mission = sub3 end

        M.subscribed = true
    end

    function M.setup()
        M.pending_damage = 0
        M.pending_dead = false
    end

    function M.available()
        local D = get_hub()
        if not D then
            return false, 'HD2Data (MDL3 Data Hub) 未加载'
        end
        if type(D.player) ~= 'function' or type(D.ready) ~= 'function' then
            return false, 'HD2Data API 不完整'
        end
        M.version = tostring(D.version or '?')
        local ok_st, state, reason = pcall(D.state)
        local ok_b, binfo = pcall(D.build)
        if ok_b and type(binfo) == 'table' then
            M.build_info = binfo
            if binfo.status == 'unsupported' then
                return false, 'HD2Data 不支持当前游戏构建：' .. tostring(binfo.reason or 'unsupported')
            end
        end
        if ok_st and (state == 'failed' or state == 'unsupported' or state == 'stopped') then
            return false, 'HD2Data 状态异常：' .. tostring(state) .. ' (' .. tostring(reason or '') .. ')'
        end
        -- wait / linking / ready 均视为可用：read_state() 会在 ready 后自动产出状态
        return true, 'HD2Data Hub ' .. M.version .. ' (' .. tostring(state or 'ok') .. ')'
    end

    local function read_local_buffs(D)
        if type(D.buffs) ~= 'function' then return 0, nil end
        local ok, b = pcall(D.buffs)
        if not ok or type(b) ~= 'table' or type(b.players) ~= 'table' then
            return 0, nil
        end
        local bleeding = 0
        local labels = {}
        for _, p in ipairs(b.players) do
            if type(p) == 'table' and p.is_local and type(p.effects) == 'table' then
                for _, ef in ipairs(p.effects) do
                    if type(ef) == 'table' and type(ef.label) == 'string' then
                        labels[#labels + 1] = ef.label
                        if ef.label == 'bleed' then
                            bleeding = 1
                        end
                    end
                end
                break
            end
        end
        return bleeding, labels
    end

    function M.read_state()
        local D = get_hub()
        if not D then
            unsubscribe_all()
            return nil, 'HD2Data 全局不可用'
        end
        local ok_r, is_ready = pcall(D.ready)
        if not ok_r or not is_ready then
            unsubscribe_all()
            local _, st, why = pcall(D.state)
            return nil, '等待 HD2Data 就绪：' .. tostring(st or '?') ..
                        (why and (' (' .. tostring(why) .. ')') or '')
        end

        ensure_subscribed(D)

        local ok_m, mission = pcall(D.mission)
        if ok_m and type(mission) == 'table' and mission.in_mission == false then
            M.pending_dead = false
            return nil, '当前不在任务中'
        end

        local ok_p, me = pcall(D.player)
        if not ok_p then
            return nil, 'HD2Data.player() 异常：' .. tostring(me)
        end
        if type(me) ~= 'table' then
            return nil, '本地玩家尚未生成（首帧租约或等待进图）'
        end

        local hp = tonumber(me.health)
        local hp_max = tonumber(me.health_max)
        if not hp or not hp_max or hp_max <= 0 then
            return nil, '本地玩家血量暂不可读'
        end

        M.last_entity_id = me.entity
        local is_dead = (me.life == 'dead') or (me.alive == false) or M.pending_dead
        if me.life == 'alive' and hp > 0 then
            M.pending_dead = false
        end

        local bleeding, effects = read_local_buffs(D)
        local st = {
            hp = math.max(0, math.min(hp, hp_max)),
            hp_max = hp_max,
            limbs = { 0, 0, 0, 0, 0, 0 },
            bleeding = bleeding,
            dead = is_dead and 1 or 0,
            life = tostring(me.life or (is_dead and 'dead' or 'alive')),
            effects = effects,
        }
        M.pending_damage = 0
        return st, nil
    end

    function M.shutdown()
        unsubscribe_all()
    end

    function M.describe()
        local b = M.build_info and M.build_info.build or '?'
        return 'hd2data hub=' .. tostring(M.version or '?') .. ' build=' .. tostring(b)
    end

    return M
end
