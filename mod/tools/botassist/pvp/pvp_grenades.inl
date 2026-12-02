// Grenade tracking, smoke occlusion, economy-aware grenade buying, throw arcs, and throw execution.

static const char* const g_pvpNadeClass[] = { "", "weapon_hegrenade", "weapon_flashbang", "weapon_smokegrenade" };
static const char* const g_pvpNadeShort[] = { "", "hegrenade", "flashbang", "smokegrenade" };

static int PvpGrenadeKind(void* e) // 1 HE, 2 flash, 3 smoke, 0 not a grenade
{
    const char* cls = ClassName(e);
    if (!cls || strcmp(cls, "grenade"))
        return 0;
    const char* m = String(F<int>(Vars(e), ME_EV_MODEL));
    if (!m)
        return 0;
    return strstr(m, "hegrenade") ? 1 : strstr(m, "flashbang") ? 2 : strstr(m, "smokegrenade") ? 3 : 0;
}

static void PvpNadeWatch(float now)
{
    if (now - g_pvpNadesAt < 0.25f && now >= g_pvpNadesAt) // (the whole map's entities: 4 times a second)
        return;
    g_pvpNadesAt = now;
    std::map<void*, PvpNade> seen;
    ForEntitiesNear(V3{ 0, 0, 0 }, 1e6f, [&](void* e) {
        int k = PvpGrenadeKind(e);
        if (!k)
            return;
        auto it = g_pvpNades.find(e);
        PvpNade n{ k, Origin(e), it != g_pvpNades.end() ? it->second.since : now };
        if (it == g_pvpNades.end())
        {
            (k == 1 ? g_pvpThrowsHe : k == 2 ? g_pvpThrowsFlash : g_pvpThrowsSmoke)++;
            void* owner = *(void**)(Vars(e) + ME_EV_OWNER);
            if (owner && Readable(owner, 4) && (F<int>(Vars(owner), EV_FLAGS) & FL_FAKECLIENT))
                g_pvpThrowsByBots++;
            if (g_aiDebug)
                AiLog("pvp: a %s thrown%s", k == 1 ? "HE" : k == 2 ? "flashbang" : "smoke",
                      owner && Readable(owner, 4) ? (" by '" + AiName(owner) + "'").c_str() : "");
        }
        seen[e] = n;
    });
    for (auto& kv : g_pvpNades)
    {
        if (kv.second.kind != 2 || seen.count(kv.first))
            continue;
        V3 at = kv.second.at;
        int blinded = 0;
        PvpForPlayers(at, 1500.0f, [&](void* b) {
            if (!(F<int>(Vars(b), EV_FLAGS) & FL_FAKECLIENT) || !Alive(b))
                return;
            V3 eye = Eye(b);
            TraceResult tr;
            if (!(Trace(eye, at, b, 1, tr) || tr.flFraction > 0.95f))
                return;
            float yaw = F<float>(Vars(b), EV_VANGLE + 4);
            float off = fabsf(AngleDiff(YawOf(at - eye), yaw));
            float t = off < 60.0f ? 2.5f : off < 110.0f ? 1.0f : 0.0f;
            t *= 1.0f - Len(at - eye) / 2000.0f;
            if (t <= 0.2f)
                return;
            PvpMood& md = PvpOf(b).mood;
            md.blindUntil = (std::max)(md.blindUntil, now + t);
            blinded++;
            if (g_aiDebug)
                AiLog("pvp: '%s' is flashed for %.1f s (%.0f degrees off, %.0f u)", AiName(b).c_str(), t, off, Len(at - eye));
        });
        g_pvpBlinded += blinded;
    }
    g_pvpNades.swap(seen);
}

static bool PvpSmokeBlocks(V3 a, V3 b, float now)
{
    for (auto& kv : g_pvpNades)
    {
        const PvpNade& n = kv.second;
        if (n.kind != 3 || now - n.since < 1.5f)
            continue;
        V3 ab = b - a, ac = n.at - a;
        float l2 = ab.x * ab.x + ab.y * ab.y + ab.z * ab.z;
        float t = l2 > 1.0f ? (ac.x * ab.x + ac.y * ab.y + ac.z * ab.z) / l2 : 0.0f;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        V3 c = a + ab * t;
        if (Len(n.at - c) < 160.0f)
            return true;
    }
    return false;
}

static unsigned char PvpNadeMask(void* bot, PvpMood& md, float now)
{
    if (now - md.nadeMaskAt < 0.5f && now >= md.nadeMaskAt)
        return md.nadeMask;
    unsigned char mask = 0;
    __try
    {
        unsigned char* pl = (unsigned char*)PrivateOf(bot);
        unsigned char* it = pl ? ItemHandle(pl + PLAYER_ITEMS + 16 * 4) : nullptr;
        for (int n = 0; it && n < 8; n++)
        {
            unsigned char* pev = *(unsigned char**)(it + 8);
            if (pev)
            {
                const char* c = String(*(int*)pev);
                if (c)
                {
                    if (strstr(c, "hegrenade"))
                        mask |= 1;
                    else if (strstr(c, "flashbang"))
                        mask |= 2;
                    else if (strstr(c, "smokegrenade"))
                        mask |= 4;
                }
            }
            it = ItemHandle(it + ITEM_NEXT);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    md.nadeMask = mask;
    md.nadeMaskAt = now;
    return mask;
}

static bool PvpCarries(void* bot, const char* what)
{
    __try
    {
        unsigned char* pl = (unsigned char*)PrivateOf(bot);
        unsigned char* it = pl ? ItemHandle(pl + PLAYER_ITEMS + 16 * 4) : nullptr;
        for (int n = 0; it && n < 8; n++)
        {
            unsigned char* pev = *(unsigned char**)(it + 8);
            if (pev && Readable(pev, 4))
            {
                const char* c = String(*(int*)pev);
                if (c && strstr(c, what))
                    return true;
            }
            it = ItemHandle(it + ITEM_NEXT);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return false;
}

static bool PvpThrowArc(void* bot, V3 eye, V3 to, float& pitchOut)
{
    V3 flat = to - eye;
    flat.z = 0;
    float dx = Len(flat), dz = to.z - eye.z, g = 800.0f * 0.5f;
    if (dx < 50.0f)
        return false;
    flat = flat * (1.0f / dx);
    for (int p = 20; p >= -70; p -= 4)
    {
        float tp = p < 0 ? -10.0f + p * 80.0f / 90.0f : -10.0f + p * 100.0f / 90.0f;
        float vel = (90.0f - tp) * 6.0f;
        if (vel > 750.0f)
            vel = 750.0f;
        float e = -tp / RAD, vx = vel * cosf(e), vz = vel * sinf(e);
        float disc = vz * vz - 2.0f * g * dz;
        if (disc < 0)
            continue;
        float t = (vz + sqrtf(disc)) / g;
        if (fabsf(vx * t - dx) > 180.0f)
            continue;
        bool clear = true;
        V3 prev = eye;
        for (int k = 1; k <= 6 && clear; k++)
        {
            float tt = t * 0.85f * k / 6.0f;
            V3 pt = eye + flat * (vx * tt);
            pt.z = eye.z + vz * tt - 0.5f * g * tt * tt;
            TraceResult tr;
            clear = Trace(prev, pt, bot, 1, tr);
            prev = pt;
        }
        if (clear)
        {
            pitchOut = (float)p;
            return true;
        }
    }
    return false;
}

static bool PvpThrowBank(void* bot, V3 eye, V3 to, float& yawOut, float& pitchOut)
{
    float baseYaw = YawOf(to - eye);
    static const float offs[] = { 0.0f, -15.0f, 15.0f, -25.0f, 25.0f, -40.0f, 40.0f };
    for (float off : offs)
    {
        float y = (baseYaw + off) / RAD, p = 12.0f / RAD;
        V3 dir{ cosf(p) * cosf(y), cosf(p) * sinf(y), sinf(p) };
        TraceResult tr;
        if (Trace(eye, eye + dir * 650.0f, bot, 1, tr) || tr.flFraction >= 1.0f)
            continue;
        if (fabsf(tr.vecPlaneNormal[2]) >= 0.5f)
            continue;
        float hitDist = tr.flFraction * 650.0f;
        if (hitDist < 120.0f)
            continue;
        V3 hit{ tr.vecEndPos[0], tr.vecEndPos[1], tr.vecEndPos[2] };
        V3 n{ tr.vecPlaneNormal[0], tr.vecPlaneNormal[1], tr.vecPlaneNormal[2] };
        V3 bouncePt = hit + n * 12.0f;
        float dn = dir.x * n.x + dir.y * n.y + dir.z * n.z;
        V3 refl = dir - n * (2.0f * dn);
        V3 toTarget = (to + V3{ 0, 0, 24 }) - bouncePt;
        float toDist = Len(toTarget);
        if (toDist < 60.0f || hitDist + toDist > 1600.0f)
            continue;
        if ((toTarget.x * refl.x + toTarget.y * refl.y + toTarget.z * refl.z) / toDist <= 0.35f)
            continue;
        TraceResult tr2;
        if (Trace(bouncePt, to + V3{ 0, 0, 24 }, bot, 1, tr2))
        {
            yawOut = baseYaw + off;
            pitchOut = -12.0f;
            return true;
        }
    }
    return false;
}

static void PvpGiveNade(void* pl, const char* cls)
{
    __try
    {
        ((GiveNamedItemFn)(MP_GIVENAMEDITEM + g_mpDelta))(pl, nullptr, cls, 1);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// Round-start grenade buying: uses real CS buy menu (client_buy_open/close) gated by buyzone and actual money (+0xca8),
// with a money-deducting GiveNamedItem fallback when the buy menu rejects bot grenade commands.
static void PvpNadeSupply(void* bot, PvpMood& md, const Personality& ps, int tier, float now)
{
    if (md.suppliedRound == md.roundStart)
        return;
    float age = now - md.roundStart;
    if (age < 0.3f)
        return;
    bool flash = ps.aggression >= 0.5f || PsBold(ps) >= 0.2f;
    bool smoke = ps.caution >= 0.55f || ps.teamwork >= 0.65f;
    bool want[4] = { false, true, flash, smoke };
    if (tier < 1) // Easy: one grenade, its kind
        want[1] = !flash && !smoke, want[3] = smoke && !flash;
    static const char* const buy[] = { "", "hegren", "flash", "sgren" };
    static const int price[] = { 0, 300, 200, 300 };
    bool saveRound = !PvpFfa() && PvpIsSaveRound(bot);
    if (saveRound)
    {
        bool wantFlash = want[2];
        bool wantHe = !wantFlash && want[1];
        want[1] = wantHe;
        want[2] = wantFlash;
        want[3] = false;
    }
    const int minEco = saveRound ? 500 : 200, reserve = saveRound ? 300 : 0;

    if (!md.supplyBought)
    {
        if (!InBuyZone(bot))
        {
            if (age > 4.0f)
                md.suppliedRound = md.roundStart;
            return;
        }
        unsigned char* pl = (unsigned char*)PrivateOf(bot);
        if (!pl || !Readable(pl + 0xca8, 4))
            return;
        int money = *(int*)(pl + 0xca8);
        if (money < minEco)
        {
            md.suppliedRound = md.roundStart; // eco round: save money
            return;
        }
        float chance = (0.60f + 0.30f * ps.aggression + 0.10f * ps.teamwork) * (saveRound ? 0.35f : 1.0f);
        if (chance > 0.95f)
            chance = 0.95f;
        if ((rand() % 1000) / 1000.0f >= chance)
        {
            md.suppliedRound = md.roundStart;
            return;
        }
        int avail = money - reserve;
        md.supplyWant = 0;
        FakeCommand(bot, "client_buy_open");
        for (int k = 1; k <= 3; k++)
        {
            if (want[k] && !PvpCarries(bot, g_pvpNadeShort[k]) && avail >= price[k])
            {
                FakeCommand(bot, buy[k]);
                avail -= price[k];
                md.supplyWant |= (unsigned char)(1 << k);
            }
        }
        FakeCommand(bot, "client_buy_close");
        if (!md.supplyWant)
        {
            md.suppliedRound = md.roundStart;
            return;
        }
        md.nadeMaskAt = -100;
        md.supplyBought = true;
        return;
    }
    if (age < 0.7f)
        return;
    md.suppliedRound = md.roundStart;
    md.supplyBought = false;
    unsigned char* pl = (unsigned char*)PrivateOf(bot);
    int curMoney = (pl && Readable(pl + 0xca8, 4)) ? *(int*)(pl + 0xca8) : 0;
    if (pl && Readable(pl + 0xca8, 4))
    {
        bool gaveAny = false;
        for (int k = 1; k <= 3; k++)
        {
            if (!(md.supplyWant & (1 << k)) || PvpCarries(bot, g_pvpNadeShort[k]))
                continue;
            int& money = *(int*)(pl + 0xca8);
            if (money >= reserve + price[k])
            {
                PvpGiveNade(pl, g_pvpNadeClass[k]);
                if (PvpCarries(bot, g_pvpNadeShort[k]))
                {
                    money -= price[k];
                    gaveAny = true;
                }
            }
        }
        curMoney = *(int*)(pl + 0xca8);
        if (gaveAny)
        {
            FakeCommand(bot, "slot2");
            FakeCommand(bot, "slot1");
            md.nadeMaskAt = -100;
        }
    }
    int boughtNow = 0;
    for (int k = 1; k <= 3; k++)
        if ((md.supplyWant & (1 << k)) && PvpCarries(bot, g_pvpNadeShort[k]))
            boughtNow++;
    g_pvpNadeBought += boughtNow;
    if (boughtNow > 0 && g_aiDebug)
        AiLog("pvp: '%s' bought %d grenade(s) ($%d left)", AiName(bot).c_str(), boughtNow, curMoney);
    md.supplyWant = 0;
}

static void PvpNadeDecide(void* bot, PvpBot& b, const Personality& ps, int team, V3 eye, float now, int tier)
{
    PvpMood& md = b.mood;
    PvpPlan& plan = b.plan;
    if (md.nadeStage || plan.nadeDone || (now < md.nextThrow && now > md.nextThrow - 60.0f))
        return;
    if (now < md.nextNadeDecide && now > md.nextNadeDecide - 30.0f)
        return;
    md.nextNadeDecide = now + 0.5f;
    bool push = plan.kind == PLAN_PUSH || plan.kind == PLAN_FLANK || plan.kind == PLAN_INVESTIGATE;
    bool hold = plan.kind == PLAN_HOLD || plan.kind == PLAN_WAIT || plan.kind == PLAN_LISTEN;
    unsigned char nmask = PvpNadeMask(bot, md, now);
    int kind = 0;
    if (push)
        kind = ps.aggression >= 0.45f && (nmask & 2) ? 2 : (nmask & 1) ? 1 : 0;
    else if (hold && (ps.caution >= 0.5f || ps.teamwork >= 0.65f))
        kind = (nmask & 4) ? 3 : 0;
    if (!kind)
        return;
    V3 spot = plan.spot;
    float d = Len(spot - eye);
    if (d < (kind == 3 ? 500.0f : 400.0f) || d > 1500.0f)
        return;
    if (kind != 3 && !PvpFfa())
    {
        bool mates = false;
        PvpForPlayers(spot, 350.0f, [&](void* m) {
            if (m != bot && Alive(m) && TeamOf(m) == team)
                mates = true;
        });
        if (mates)
            return;
    }
    float& tl = g_pvpTeamNadeAt[team >= 0 && team < 4 ? team : 0];
    if (now - tl < 3.0f && now >= tl)
        return;
    V3 to = kind == 2 ? spot + V3{ 0, 0, 40 } : eye + (spot - eye) * 0.85f;
    if (kind != 2)
        to.z = spot.z;
    float yaw = YawOf(to - eye), pitch = 0.0f;
    if (!PvpThrowArc(bot, eye, to, pitch) && !PvpThrowBank(bot, eye, to, yaw, pitch))
    {
        g_pvpNadeNoArc++;
        return;
    }
    // Only mark the plan/team cooldown once all checks and arc succeed.
    plan.nadeDone = true;
    tl = now;
    md.nadeKind = kind;
    md.nadeStage = 1;
    md.nadeStageAt = now;
    md.nadePitch = pitch;
    md.nadeYaw = yaw;
    md.nextThrow = now + 25.0f - 2.0f * (tier > 2 ? tier - 2 : 0);
    g_pvpNadeTries++;
    FakeCommand(bot, g_pvpNadeClass[kind]);
    if (g_aiDebug)
        AiLog("pvp: '%s' throws a %s at '%s' (%.0f u, pitch %.0f, plan %s)", AiName(bot).c_str(), g_pvpNadeShort[kind],
              AiName(plan.enemy).c_str(), d, pitch, g_pvpPlanNames[plan.kind]);
}

static void PvpDeathSpotFlash(void* bot, PvpBot& b, const Personality& ps, int team, V3 eye, float now, int tier)
{
    if (PvpRespawnMode() || (team != 1 && team != 2) || g_pvpDeathSpots[team].empty() || ps.aggression < 0.55f)
        return;
    PvpMood& md = b.mood;
    if (md.nadeStage || (now < md.nextThrow && now > md.nextThrow - 60.0f))
        return;
    if (now < md.nextDeathFlash && now > md.nextDeathFlash - 30.0f)
        return;
    md.nextDeathFlash = now + 1.0f;
    if (!(PvpNadeMask(bot, md, now) & 2))
        return;
    float& tl = g_pvpTeamNadeAt[team];
    if (now - tl < 3.0f && now >= tl)
        return;
    struct SpotCand
    {
        float d;
        const PvpDeathSpot* s;
    };
    std::vector<SpotCand> cands;
    for (const PvpDeathSpot& s : g_pvpDeathSpots[team])
    {
        if (g_pvpRoundIdx - s.roundIdx >= 3 || PvpDeathClearedHas(md.deathCleared, s.id))
            continue;
        float d = Len(s.killerPos - eye);
        if (d < 350.0f || d > 1400.0f)
            continue;
        cands.push_back({ d, &s });
    }
    if (cands.empty())
        return;
    std::sort(cands.begin(), cands.end(), [](const SpotCand& a, const SpotCand& c) { return a.d < c.d; });
    size_t limit = cands.size() < 2 ? cands.size() : 2;
    for (size_t i = 0; i < limit; i++)
    {
        const PvpDeathSpot& s = *cands[i].s;
        float d = cands[i].d;
        TraceResult tr;
        if (Trace(eye, s.killerPos, bot, 1, tr))
            continue;
        bool mates = false;
        PvpForPlayers(s.killerPos, 350.0f, [&](void* m) {
            if (m != bot && Alive(m) && TeamOf(m) == team)
                mates = true;
        });
        if (mates)
            continue;
        V3 to = s.killerPos + V3{ 0, 0, 40 };
        float yaw = YawOf(to - eye), pitch = 0.0f;
        if (!PvpThrowArc(bot, eye, to, pitch) && !PvpThrowBank(bot, eye, to, yaw, pitch))
            continue;
        if (!PvpDeathClearedHas(md.deathCleared, s.id))
            md.deathCleared.push_back(s.id);
        tl = now;
        md.nadeKind = 2;
        md.nadeStage = 1;
        md.nadeStageAt = now;
        md.nadePitch = pitch;
        md.nadeYaw = yaw;
        md.nextThrow = now + 25.0f - 2.0f * (tier > 2 ? tier - 2 : 0);
        g_pvpNadeTries++;
        g_pvpDeathFlashes++;
        FakeCommand(bot, g_pvpNadeClass[2]);
        if (g_aiDebug)
            AiLog("pvp: '%s' flashes death spot #%d killer angle (%.0f u)", AiName(bot).c_str(), s.id, d);
        return;
    }
}

static bool PvpThrowStep(void* bot, BotState& st, unsigned char* v, float* aim, float& fwd, float& side, unsigned short& buttons,
                         float now)
{
    PvpMood& md = PvpOf(bot).mood;
    if (!md.nadeStage)
        return false;
    float in = now - md.nadeStageAt;
    const char* m = String(F<int>(v, EV_WEAPONMODEL));
    bool holding = m && strstr(m, g_pvpNadeShort[md.nadeKind]);
    if (!Alive(bot) || in < 0 || in > 3.0f || (md.nadeStage == 1 && !holding && in > 1.2f))
    {
        g_pvpNadeAborts++;
        md.nadeStage = 0;
        if (Alive(bot))
            FakeCommand(bot, "slot1");
        return false;
    }
    bool pinned = false;
    if (md.nadeStage == 2)
    {
        unsigned char* p = (unsigned char*)PrivateOf(bot);
        unsigned char* w = p && Readable(p + PL_ACTIVE_ITEM, 4) ? *(unsigned char**)(p + PL_ACTIVE_ITEM) : nullptr;
        pinned = w && Readable(w + WPN_START_THROW, 4) && *(float*)(w + WPN_START_THROW) != 0.0f;
    }
    if (md.nadeStage == 1 && holding)
        md.nadeStage = 2, md.nadeStageAt = now, in = 0;
    else if (md.nadeStage == 2 && pinned && in > 0.3f)
        md.nadeStage = 3, md.nadeStageAt = now, in = 0, g_pvpNadeThrown++, md.nadeMaskAt = -100;
    else if (md.nadeStage == 2 && in > 1.5f)
    {
        g_pvpNadeAborts++;
        md.nadeStage = 0;
        FakeCommand(bot, "slot1");
        return false;
    }
    else if (md.nadeStage == 3 && in > 0.6f)
    {
        md.nadeStage = 0;
        FakeCommand(bot, "slot1");
        return false;
    }
    buttons &= ~IN_ATTACK;
    if (md.nadeStage == 2)
        buttons |= IN_ATTACK;
    if (md.nadeStage >= 2)
    {
        fwd = side = 0;
        buttons &= ~IN_JUMP;
    }
    aim[0] = md.nadePitch;
    aim[1] = AngleDiff(md.nadeYaw, 0.0f);
    PvpApplyView(v, aim);
    st.driven = true;
    st.pvpControl = true;
    return true;
}
