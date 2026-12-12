-- sources/hd2data.lua —— MDL3 3.0.0-dev.47+ / dev.70+ 官方 HD2 Data Hub（全局 HD2Data）只读源
-- 规范依据：Zer0TheObserver/MDL3-preview (hd2data_field_reference_v0_7_0.md / HD2Data_API_zh_en.md)
--
-- 设计要点：
--   * 不在顶层缓存 HD2Data（加载顺序不固定，Hub 重启后全局会变）；
--   * 只调用只读接口 D.player()、D.buffs()、D.zones(entity)（0.7+），绝不调用游戏自身函数；
--   * Data Hub 0.6.5+ 支持 D.set_rate('buffs', 30, OWNER) 提升状态效果刷新率（默认 4 Hz），关闭时撤销；
--   * Data Hub 0.7+ 支持 D.zones(me.entity) + entity_damaged.zones + entity_zone_damaged 读取真实 6 部位肢体毁伤；
--   * 租约模型：每帧调用 D.player()/D.zones() 续期 3 秒租约；第一帧返回 nil 属于正常等待。
return function(H)
    local BUFFS_RATE_HZ = 30

    -- 协议按 HUD 顺序：1=头部, 2=胸部, 3=左臂, 4=右臂, 5=左腿, 6=右腿
    local ZONE_NAME_TO_SLOT = {
        head = 1,
        chest = 2,
        torso = 2,
        left_arm = 3,
        arm_left = 3,
        l_arm = 3,
        right_arm = 4,
        arm_right = 4,
        r_arm = 4,
        left_leg = 5,
        leg_left = 5,
        l_leg = 5,
        right_leg = 6,
        leg_right = 6,
        r_leg = 6,
    }

    local M = {
        name = 'hd2data',
        version = nil,
        build_info = nil,
        subscribed = false,
        subs = {},
        last_entity_id = nil,
        pending_damage = 0,
        pending_dead = false,
        pending_limbs = {},
        buffs_rate_set = false,
        zones_supported = false,
    }

    local OWNER = (type(H) == 'table' and H.NAME) or 'mods/hd2coyote/hd2_coyote'

    local function get_hub()
        local ok, D = pcall(rawget, _G, 'HD2Data')
        if not ok or type(D) ~= 'table' then
            local ok2, D2 = pcall(function() return _G.HD2Data end)
            if ok2 and type(D2) == 'table' then D = D2 else return nil end
        end
        return D
    end

    local function clear_pending_limbs()
        for k in pairs(M.pending_limbs) do
            M.pending_limbs[k] = nil
        end
    end

    local function zone_to_slot(z)
        if type(z) ~= 'table' then return nil end
        local name = z.name
        if type(name) == 'string' and #name > 0 then
            local key = string.lower(name)
            local mapped = ZONE_NAME_TO_SLOT[key]
            if mapped then return mapped end
            -- 若是已识别的非肢体部位名（如 cape/shield），不要按 index 误映射到肢体槽
            if string.sub(key, 1, 5) ~= 'zone_' then
                return nil
            end
        end
        -- 未解析哈希（zone_<hash>）或无 name 时，按 Helldiver 化身部位序号 0..5 兜底
        local idx = tonumber(z.index)
        if idx and idx >= 0 and idx <= 5 and idx == math.floor(idx) then
            return idx + 1
        end
        return nil
    end

    local function is_zone_injured(z)
        if type(z) ~= 'table' then return false end
        if z.destroyed ~= nil then
            return z.destroyed == true
        end
        local hp = tonumber(z.health)
        local max_hp = tonumber(z.max)
        if hp and max_hp and max_hp > 0 and hp <= 0 then
            return true
        end
        return false
    end

    local function record_event_zones(e)
        if type(e) ~= 'table' or type(e.zones) ~= 'table' then return end
        for _, z in ipairs(e.zones) do
            local slot = zone_to_slot(z)
            if slot and z.destroyed == true then
                M.pending_limbs[slot] = 1
            end
        end
    end

    local function event_entity_id(e)
        if type(e) ~= 'table' then return nil end
        if e.entity_id ~= nil then return e.entity_id end
        if type(e.entity) == 'table' then return e.entity.id end
        return nil
    end

    local function has_event(D, name)
        if type(D.events) ~= 'function' then return true end
        local ok, evs = pcall(D.events)
        if not ok or type(evs) ~= 'table' then return true end
        for _, ev in ipairs(evs) do
            if ev == name then return true end
        end
        return false
    end

    local function withdraw_rates(D)
        if not M.buffs_rate_set then return end
        local hub = D or get_hub()
        if hub and type(hub.set_rate) == 'function' then
            pcall(hub.set_rate, 'buffs', nil, OWNER)
        end
        M.buffs_rate_set = false
    end

    local function ensure_rates(D)
        if M.buffs_rate_set or type(D.set_rate) ~= 'function' then return end
        local ok, applied = pcall(D.set_rate, 'buffs', BUFFS_RATE_HZ, OWNER)
        if ok and applied ~= false then
            M.buffs_rate_set = true
        end
    end

    local function unsubscribe_all(D)
        for k, sub in pairs(M.subs) do
            if type(sub) == 'table' and type(sub.unsubscribe) == 'function' then
                pcall(sub.unsubscribe, sub)
            end
            M.subs[k] = nil
        end
        M.subscribed = false
        withdraw_rates(D)
    end

    local function ensure_subscribed(D)
        ensure_rates(D)
        if M.subscribed or type(D.on) ~= 'function' then return end
        local ok1, sub1 = pcall(D.on, 'entity_damaged', function(e)
            if type(e) ~= 'table' then return end
            if e.avatar and M.last_entity_id and event_entity_id(e) == M.last_entity_id then
                local dmg = tonumber(e.damage) or 0
                if dmg > 0 then M.pending_damage = M.pending_damage + dmg end
                if e.downed then M.pending_dead = false end
                record_event_zones(e)
            end
        end, { owner = OWNER, id = 'local_damaged' })
        if ok1 and sub1 then M.subs.damaged = sub1 end

        if has_event(D, 'entity_zone_damaged') then
            local ok_z, sub_z = pcall(D.on, 'entity_zone_damaged', function(e)
                if type(e) ~= 'table' then return end
                if e.avatar and M.last_entity_id and event_entity_id(e) == M.last_entity_id then
                    record_event_zones(e)
                end
            end, { owner = OWNER, id = 'local_zone_damaged' })
            if ok_z and sub_z then M.subs.zone_damaged = sub_z end
        end

        local ok2, sub2 = pcall(D.on, 'entity_died', function(e)
            if type(e) ~= 'table' then return end
            if e.avatar and M.last_entity_id and event_entity_id(e) == M.last_entity_id then
                M.pending_dead = true
            end
        end, { owner = OWNER, id = 'local_died' })
        if ok2 and sub2 then M.subs.died = sub2 end

        local ok3, sub3 = pcall(D.on, 'mission_started', function()
            M.pending_damage = 0
            M.pending_dead = false
            clear_pending_limbs()
        end, { owner = OWNER, id = 'mission_reset' })
        if ok3 and sub3 then M.subs.mission = sub3 end

        M.subscribed = true
    end

    function M.setup()
        M.pending_damage = 0
        M.pending_dead = false
        M.last_entity_id = nil
        clear_pending_limbs()
        M.buffs_rate_set = false
        M.zones_supported = false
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
        M.zones_supported = (type(D.zones) == 'function')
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

    local function read_local_limbs(D, entity_id)
        local limbs = { 0, 0, 0, 0, 0, 0 }
        if type(D.zones) == 'function' and entity_id ~= nil then
            M.zones_supported = true
            local ok, zones = pcall(D.zones, entity_id)
            if ok and type(zones) == 'table' then
                for _, z in ipairs(zones) do
                    local slot = zone_to_slot(z)
                    if slot and is_zone_injured(z) then
                        limbs[slot] = 1
                    end
                end
            end
        end
        -- 合并本帧前由 entity_damaged / entity_zone_damaged 捕获的瞬时断肢（防止两帧间打针漏报）
        for slot = 1, 6 do
            if M.pending_limbs[slot] == 1 then
                limbs[slot] = 1
            end
        end
        clear_pending_limbs()
        return limbs
    end

    function M.read_state()
        local D = get_hub()
        if not D then
            unsubscribe_all(nil)
            return nil, 'HD2Data 全局不可用'
        end
        local ok_r, is_ready = pcall(D.ready)
        if not ok_r or not is_ready then
            unsubscribe_all(D)
            local _, st, why = pcall(D.state)
            return nil, '等待 HD2Data 就绪：' .. tostring(st or '?') ..
                        (why and (' (' .. tostring(why) .. ')') or '')
        end

        ensure_subscribed(D)

        local ok_m, mission = pcall(D.mission)
        if ok_m and type(mission) == 'table' and mission.in_mission == false then
            M.pending_dead = false
            clear_pending_limbs()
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

        -- 玩家增援/重生换新化身时，清空旧化身的待消费肢体事件
        if M.last_entity_id ~= nil and me.entity ~= M.last_entity_id then
            clear_pending_limbs()
        end
        M.last_entity_id = me.entity

        local is_dead = (me.life == 'dead') or (me.alive == false) or M.pending_dead
        if me.life == 'alive' and hp > 0 then
            M.pending_dead = false
        end

        local limbs = read_local_limbs(D, me.entity)
        local bleeding, effects = read_local_buffs(D)
        local st = {
            hp = math.max(0, math.min(hp, hp_max)),
            hp_max = hp_max,
            limbs = limbs,
            bleeding = bleeding,
            dead = is_dead and 1 or 0,
            life = tostring(me.life or (is_dead and 'dead' or 'alive')),
            effects = effects,
        }
        M.pending_damage = 0
        return st, nil
    end

    function M.shutdown()
        unsubscribe_all(nil)
        clear_pending_limbs()
    end

    function M.describe()
        local b = M.build_info and M.build_info.build or '?'
        local caps = {}
        if M.zones_supported then caps[#caps + 1] = 'zones' end
        if M.buffs_rate_set then caps[#caps + 1] = 'buffs@' .. tostring(BUFFS_RATE_HZ) .. 'Hz' end
        local extra = (#caps > 0) and (' [' .. table.concat(caps, ',') .. ']') or ''
        return 'hd2data hub=' .. tostring(M.version or '?') .. ' build=' .. tostring(b) .. extra
    end

    return M
end
