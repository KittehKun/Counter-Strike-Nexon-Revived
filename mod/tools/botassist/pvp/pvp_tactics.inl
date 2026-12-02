// Tactical plans on memory/sound, search, cover selection, round roles, and checking corners.

static void PvpPlanEnd(void* bot, PvpPlan& plan, const char* why)
{
    if (plan.kind && g_aiDebug)
        AiLog("pvp: '%s' ends its %s (%s, %.1f s)", AiName(bot).c_str(), g_pvpPlanNames[plan.kind], why, Now() - plan.since);
    plan = PvpPlan();
}

static bool PvpFlankPoint(V3 me, V3 spot, V3& out)
{
    if (g_nav.areas.empty())
        return false;
    V3 toMe = me - spot;
    toMe.z = 0;
    float dMe = Len2D(toMe);
    if (dMe < 1.0f)
        return false;
    struct Cand
    {
        float score;
        V3 p;
    };
    std::vector<Cand> c;
    for (int i = 0; i < 60; i++)
    {
        const NavArea& a = g_nav.areas[rand() % g_nav.areas.size()];
        V3 p = a.center;
        V3 d = p - spot;
        d.z = 0;
        float r = Len2D(d);
        if (r < 400.0f || r > 900.0f || fabsf(p.z - spot.z) > 150.0f)
            continue;
        float cosA = (d.x * toMe.x + d.y * toMe.y) / (r * dMe);
        if (cosA > 0.35f)
            continue;
        c.push_back({ Len2D(p - me), p });
    }
    std::sort(c.begin(), c.end(), [](const Cand& a, const Cand& b) { return a.score < b.score; });
    for (size_t i = 0; i < c.size() && i < 4; i++)
    {
        std::vector<V3> path;
        if (!FindPath(me, c[i].p, path) || path.size() < 2)
            continue;
        float len = 0;
        for (size_t k = 1; k < path.size(); k++)
            len += Len(path[k] - path[k - 1]);
        if (len <= 2.5f * dMe + 800.0f)
        {
            out = c[i].p + V3{ 0, 0, 36 };
            return true;
        }
    }
    return false;
}

static void PvpPlanStart(void* bot, PvpPlan& plan, void* enemy, const PvpSeen& mem, const Personality& ps, const PvpMood& mood,
                         int team, V3 me, int known, float now, int tier)
{
    float hp = F<float>(Vars(bot), EV_HEALTH);
    bool hurt = hp < 40.0f, shaken = now - mood.hitAt < 3.0f && hp < 70.0f;
    int mates = 0;
    PvpForPlayers(me, 800.0f, [&](void* e) {
        if (e != bot && (F<int>(Vars(e), EV_FLAGS) & FL_CLIENT) && Alive(e) && !PvpFfa() && TeamOf(e) == team)
            mates++;
    });
    bool outnumbered = known > mates + 2;
    bool planted = !g_meBombs.empty();
    bool respawn = PvpRespawnMode();
    plan = PvpPlan();
    plan.enemy = enemy;
    plan.spot = mem.lastPos;
    plan.since = now;
    int kind;
    if ((respawn ? hp < 35.0f : hurt || shaken) || planted)
        kind = PLAN_HOLD;
    else if (ps.archetype == PS_RUSHER && hp >= 30.0f && !outnumbered)
        kind = PLAN_PUSH;
    else if (ps.archetype == PS_ANCHOR)
        kind = PLAN_HOLD;
    else if (ps.archetype == PS_LURKER && tier >= 1)
        kind = PLAN_FLANK;
    else if (ps.archetype == PS_SUPPORT && !PvpFfa())
        kind = (now < mood.tradeUntil) ? PLAN_PUSH : PLAN_WAIT;
    else if (ps.teamwork < 0.38f && ps.patience >= 0.55f && tier >= 2)
        kind = PLAN_FLANK;
    else if (ps.teamwork >= 0.6f && !PvpFfa())
        kind = PLAN_WAIT;
    else if ((ps.aggression >= 0.6f || PsBold(ps) >= 0.15f) && !outnumbered)
        kind = PLAN_PUSH;
    else
        kind = PLAN_HOLD;
    if (kind == PLAN_FLANK && !PvpFlankPoint(me, plan.spot, plan.via))
        kind = ps.aggression >= 0.5f ? PLAN_PUSH : PLAN_HOLD;
    plan.viaDone = kind != PLAN_FLANK;
    plan.kind = kind;
    float len = kind == PLAN_PUSH ? (ps.archetype == PS_RUSHER ? 5.5f : 4.0f) + 4.0f * ps.aggression
              : kind == PLAN_FLANK ? 6.0f + 6.0f * ps.patience
              : respawn ? 1.2f + 1.2f * ps.patience
              : kind == PLAN_WAIT ? 2.0f + 5.0f * ps.teamwork : 2.5f + 4.0f * ps.patience;
    plan.until = now + (len > 12.0f ? 12.0f : len);
    bool stays = !respawn && (hurt || planted || ps.caution > 0.6f || ps.archetype == PS_ANCHOR);
    plan.escalateAt = stays ? plan.until + 1.0f
                    : respawn && (kind == PLAN_HOLD || kind == PLAN_WAIT) ? now + 0.8f + 0.8f * ps.patience
                    : kind == PLAN_HOLD ? now + 1.0f + 2.0f * ps.patience
                    : kind == PLAN_WAIT ? now + 1.5f + 3.0f * ps.teamwork
                                        : plan.until + 1.0f;
    if (plan.escalateAt < plan.until + 1.0f && plan.escalateAt + 2.0f > plan.until)
        plan.until = plan.escalateAt + 2.0f;
    plan.nextPeek = now + 0.6f + (rand() % 80) / 100.0f;
    plan.prefireLeft = (kind == PLAN_PUSH && ((ps.archetype == PS_RUSHER && tier >= 2) || (ps.aggression >= 0.65f && tier >= 4)))
                     ? 0.35f : 0.0f;
    g_pvpPlans[kind]++;
    if (g_aiDebug)
        AiLog("pvp: '%s' lost sight of '%s': %s (%.0f u away; aggression %.2f, caution %.2f, teamwork %.2f, patience %.2f%s%s%s%s)",
              AiName(bot).c_str(), AiName(enemy).c_str(), g_pvpPlanNames[kind], Len(plan.spot - me), ps.aggression, ps.caution,
              ps.teamwork, ps.patience, hurt ? ", hurt" : "", shaken ? ", shaken" : "", outnumbered ? ", outnumbered" : "",
              planted ? ", bomb planted" : "");
}

struct PvpSites
{
    int level = -1;
    std::vector<V3> sites;
    V3 tSpawn{}, ctSpawn{};
    bool ok = false;
};
static PvpSites g_pvpSites;

static const PvpSites& PvpSitesNow()
{
    if (g_pvpSites.level == g_nav.level)
        return g_pvpSites;
    g_pvpSites = PvpSites();
    g_pvpSites.level = g_nav.level;
    V3 t{}, ct{};
    int nt = 0, nct = 0;
    ForEntitiesNear(V3{ 0, 0, 0 }, 1e6f, [&](void* e) {
        const char* cls = ClassName(e);
        if (!cls)
            return;
        if (!strcmp(cls, "func_bomb_target"))
        {
            V3 lo = Vec((float*)(Vars(e) + EV_ABSMIN)), hi = Vec((float*)(Vars(e) + EV_ABSMAX));
            g_pvpSites.sites.push_back((lo + hi) * 0.5f);
        }
        else if (!strcmp(cls, "info_bomb_target"))
            g_pvpSites.sites.push_back(Origin(e));
        else if (!strcmp(cls, "info_player_deathmatch"))
            t = t + Origin(e), nt++;
        else if (!strcmp(cls, "info_player_start"))
            ct = ct + Origin(e), nct++;
    });
    if (nt)
        g_pvpSites.tSpawn = t * (1.0f / nt);
    if (nct)
        g_pvpSites.ctSpawn = ct * (1.0f / nct);
    g_pvpSites.ok = !g_pvpSites.sites.empty() && nt && nct;
    if (g_pvpSites.ok && g_nav.ok && !g_nav.areas.empty())
    {
        for (V3& site : g_pvpSites.sites)
        {
            V3 bestPt = site;
            float bestD = 1e9f;
            bool bestBoth = false;
            std::vector<V3> path;
            for (const NavArea& a : g_nav.areas)
            {
                V3 cand = a.center + V3{ 0, 0, 36 };
                float d = Len2D(cand - site);
                if (d > 350.0f)
                    continue;
                if (!FindPath(g_pvpSites.tSpawn, cand, path))
                    continue;
                bool ctOk = FindPath(g_pvpSites.ctSpawn, cand, path);
                if ((ctOk && !bestBoth) || (ctOk == bestBoth && d < bestD))
                {
                    bestPt = cand;
                    bestD = d;
                    bestBoth = ctOk;
                }
            }
            site = bestPt;
        }
    }
    Log("pvp control: %s: %d bomb sites%s", g_nav.map.c_str(), (int)g_pvpSites.sites.size(),
        g_pvpSites.ok ? ", spawns found: round roles on" : ": no round roles");
    return g_pvpSites;
}

static int PvpNextWaypoint(void* bot, BotState& st, V3 pos, V3 goal, float arrive, V3& out)
{
    PvpMood& md = PvpOf(bot).mood;
    float now = Now();
    if (now < md.navFailUntil && Len2D(goal - md.navFailGoal) < 120.0f)
        return -1;
    if (!NextWaypoint(bot, st, pos, goal, arrive, out, false))
        return 0;
    if (g_nav.ok && st.path.size() == 1)
    {
        int aFrom = AreaAt(pos), aTo = AreaAt(goal);
        if ((aFrom < 0 || aFrom != aTo) && (Len2D(out - pos) > 200.0f || !BodyClear(bot, pos, out)))
        {
            st.path.clear();
            md.navFailUntil = now + 2.0f;
            md.navFailGoal = goal;
            return -1;
        }
    }
    if (st.navStuck >= 3)
    {
        st.path.clear();
        md.navFailUntil = now + 2.0f;
        md.navFailGoal = goal;
        return -1;
    }
    return 1;
}

static bool PvpHasBombLos(void* bot, V3 eyePos, V3 bombPos)
{
    TraceResult tr;
    return Trace(eyePos, bombPos + V3{ 0, 0, 20 }, bot, 1, tr) || tr.flFraction > 0.95f;
}

static bool PvpPickPostPlantSpot(void* bot, V3 me, V3 bombPos, V3& out)
{
    if (!g_nav.ok || g_nav.areas.empty())
        return false;
    struct Cand
    {
        float score;
        V3 pos;
    };
    std::vector<Cand> cands;
    for (const NavArea& a : g_nav.areas)
    {
        V3 c = a.center + V3{ 0, 0, 36 };
        float db = Len2D(c - bombPos);
        if (db < 140.0f || db > 650.0f || fabsf(c.z - bombPos.z) > 180.0f)
            continue;
        float sc = Len2D(c - me) + (db >= 250.0f && db <= 500.0f ? -80.0f : 0.0f);
        for (auto& kv : g_pvpBots)
        {
            if (kv.first == bot || !Alive(kv.first) || TeamOf(kv.first) != 1)
                continue;
            if ((kv.second.mood.hasPostPlantSpot && Len2D(kv.second.mood.postPlantSpot - c) < 180.0f) ||
                Len2D(Origin(kv.first) - c) < 160.0f)
            {
                sc += 400.0f;
                break;
            }
        }
        cands.push_back({ sc, c });
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.score < y.score; });
    std::vector<V3> path;
    size_t traceLimit = cands.size() < 16 ? cands.size() : 16;
    int pathTries = 0;
    for (size_t i = 0; i < traceLimit && pathTries < 6; i++)
    {
        if (!PvpHasBombLos(bot, cands[i].pos + V3{ 0, 0, 28 }, bombPos))
            continue;
        pathTries++;
        if (FindPath(me, cands[i].pos, path))
        {
            out = cands[i].pos;
            return true;
        }
    }
    return false;
}

static bool PvpIsSaveRound(void* bot)
{
    if (!PvpRoundMode())
        return false;
    int team = TeamOf(bot);
    if (team != 1 && team != 2)
        return false;
    PvpMaybeAdvanceRound(Now());
    if (g_pvpTeamEcoRound[team] != g_pvpRoundIdx)
    {
        g_pvpTeamEcoRound[team] = g_pvpRoundIdx;
        int sum = 0, cnt = 0;
        PvpForPlayers(V3{ 0, 0, 0 }, 1e6f, [&](void* m) {
            if (!(F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) || !Alive(m) || TeamOf(m) != team)
                return;
            unsigned char* pl = (unsigned char*)PrivateOf(m);
            if (pl && Readable(pl + 0xca8, 4))
            {
                sum += *(int*)(pl + 0xca8);
                cnt++;
            }
        });
        int avg = cnt > 0 ? sum / cnt : 0;
        g_pvpTeamSave[team] = (g_pvpRoundIdx > 1 && cnt > 0 && avg < 2200);
        if (g_pvpTeamSave[team])
        {
            g_pvpEcoSaves++;
            if (g_aiDebug)
                AiLog("pvp: team %d calls a save round (avg $%d across %d players)", team, avg, cnt);
        }
    }
    return g_pvpTeamSave[team];
}

static float PvpSightYaw(void* bot, V3 eye, float prefYaw)
{
    static const float offs[] = { 0, 25, -25, 50, -50, 75, -75, 105, -105, 135, -135, 180 };
    float bestScore = -1e9f, bestYaw = prefYaw;
    for (float off : offs)
    {
        float y = prefYaw + off;
        float r = y / RAD;
        V3 to = eye + V3{ cosf(r) * 600.0f, sinf(r) * 600.0f, 0.0f };
        TraceResult tr;
        Trace(eye, to, bot, 1, tr);
        float score = tr.flFraction * 600.0f - fabsf(off) * 1.2f;
        if (score > bestScore)
        {
            bestScore = score;
            bestYaw = y;
        }
    }
    return bestYaw;
}

static bool PvpRoundRole(void* bot, BotState& st, PvpBot& b, const Personality& ps, int team, V3 me, float now, float viewYaw,
                         float& fwd, float& side, int& role, bool& holdAim, float& holdYaw, bool& holdDuck, bool& walkQuiet)
{
    role = 0;
    holdAim = false;
    holdDuck = false;
    walkQuiet = false;
    PvpMood& mood = b.mood;
    mood.holdingAngle = false;
    if (!PvpRoundMode())
        return false;
    if (!g_meBombs.empty())
    {
        if (g_pvpBombPlantedAt < 0)
            g_pvpBombPlantedAt = now;
        V3 bombPos = g_meBombs[0].at;
        if (team == 2)
        {
            int aliveCTs = 0, nearCTs = 0;
            PvpForPlayers(V3{ 0, 0, 0 }, 1e6f, [&](void* m) {
                if (!(F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) || !Alive(m) || TeamOf(m) != 2)
                    return;
                aliveCTs++;
                if (Len2D(Origin(m) - bombPos) < 650.0f)
                    nearCTs++;
            });
            float dist = Len2D(me - bombPos);
            if (aliveCTs >= 2 && nearCTs < 2 && now - g_pvpBombPlantedAt < 25.0f && dist >= 450.0f && dist <= 1050.0f)
            {
                if (mood.retakeWaitAt != g_pvpBombPlantedAt)
                {
                    mood.retakeWaitAt = g_pvpBombPlantedAt;
                    mood.retakeWaitUntil = now + 4.5f;
                    g_pvpRetakeWaits++;
                    if (g_aiDebug)
                        AiLog("pvp: '%s' (CT) stages outside site to group for retake (%.0f u)", AiName(bot).c_str(), dist);
                }
                if (now < mood.retakeWaitUntil)
                {
                    role = PLAN_RETAKE_WAIT;
                    fwd = side = 0;
                    return true;
                }
            }
            role = PLAN_RETAKE;
            V3 wp;
            if (PvpNextWaypoint(bot, st, me, bombPos, 140.0f, wp) != 1)
                return false;
            float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
            fwd = cosf(rel) * 250.0f;
            side = -sinf(rel) * 250.0f;
            return true;
        }
        if (team == 1)
        {
            float db = Len2D(me - bombPos);
            int siteTs = 0;
            for (auto& kv : g_pvpBots)
            {
                if (kv.first == bot || !Alive(kv.first) || TeamOf(kv.first) != 1)
                    continue;
                if (Len2D(Origin(kv.first) - bombPos) <= 650.0f ||
                    (kv.second.mood.hasPostPlantSpot && Len2D(kv.second.mood.postPlantSpot - bombPos) <= 650.0f))
                    siteTs++;
            }
            if (siteTs >= 5 && db > 650.0f && !mood.hasPostPlantSpot)
                return false;
            role = PLAN_POST_PLANT;
            if (!mood.postPlantLogged)
            {
                mood.postPlantLogged = true;
                g_pvpPostPlants++;
                if (g_aiDebug)
                    AiLog("pvp: '%s' (T) holds post-plant around the bomb", AiName(bot).c_str());
            }
            if (db >= 100.0f && db <= 650.0f && PvpHasBombLos(bot, Eye(bot), bombPos))
            {
                fwd = side = 0;
                holdYaw = YawOf(bombPos - me);
                holdAim = true;
                mood.holdingAngle = true;
                holdDuck = (ps.caution > 0.6f || ps.archetype == PS_ANCHOR);
                return true;
            }
            if (!mood.hasPostPlantSpot || now - mood.postPlantSpotAt > 8.0f || Len2D(mood.postPlantSpot - bombPos) > 700.0f)
            {
                float stagger = (st.slot & 7) * 0.08f;
                if (!(mood.postPlantSpotAt < g_pvpBombPlantedAt && now - g_pvpBombPlantedAt < stagger))
                {
                    mood.hasPostPlantSpot = PvpPickPostPlantSpot(bot, me, bombPos, mood.postPlantSpot);
                    mood.postPlantSpotAt = now;
                }
            }
            V3 goal = mood.hasPostPlantSpot ? mood.postPlantSpot : bombPos;
            float arrive = mood.hasPostPlantSpot ? 70.0f : 180.0f;
            V3 wp;
            int nav = PvpNextWaypoint(bot, st, me, goal, arrive, wp);
            if (nav < 0)
            {
                mood.hasPostPlantSpot = false;
                return false;
            }
            if (nav == 0)
            {
                fwd = side = 0;
                holdYaw = YawOf(bombPos - me);
                holdAim = true;
                mood.holdingAngle = true;
                return true;
            }
            float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
            fwd = cosf(rel) * 250.0f;
            side = -sinf(rel) * 250.0f;
            return true;
        }
        return false;
    }
    g_pvpBombPlantedAt = -100;
    mood.hasPostPlantSpot = false;
    const PvpSites& ps_ = PvpSitesNow();
    if (!ps_.ok)
        return false;
    float age = now - mood.roundStart;
    if (team == 1 || team == 2)
    {
        if (ps.archetype == PS_SUPPORT && age < 55.0f)
        {
            if (now - mood.buddyAt > 0.5f || now < mood.buddyAt || !mood.buddy || !Alive(mood.buddy))
            {
                mood.buddyAt = now;
                void* bestPref = nullptr;
                void* bestAny = nullptr;
                float dPref = 1400.0f, dAny = 1400.0f;
                PvpForPlayers(me, 1400.0f, [&](void* m) {
                    if (m == bot || !(F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) || !Alive(m) || TeamOf(m) != team)
                        return;
                    float d = Len2D(Origin(m) - me);
                    bool pref = IsHuman(m);
                    if (!pref && (F<int>(Vars(m), EV_FLAGS) & FL_FAKECLIENT))
                    {
                        int ma = PersonalityOf(m).archetype;
                        pref = (ma != PS_SUPPORT && ma != PS_LURKER);
                    }
                    if (pref && d < dPref)
                        dPref = d, bestPref = m;
                    if (d < dAny)
                        dAny = d, bestAny = m;
                });
                mood.buddy = bestPref ? bestPref : bestAny;
            }
            if (mood.buddy && Alive(mood.buddy))
            {
                float bd = Len2D(Origin(mood.buddy) - me);
                if (bd > 340.0f)
                {
                    V3 wp;
                    if (PvpNextWaypoint(bot, st, me, Origin(mood.buddy), 220.0f, wp) == 1)
                    {
                        role = PLAN_BUDDY;
                        if (!mood.roleLogged)
                        {
                            mood.roleLogged = true;
                            g_pvpRoles[PLAN_BUDDY]++;
                            if (g_aiDebug)
                                AiLog("pvp: '%s' (Support) tethers to '%s' (%.0f u)", AiName(bot).c_str(),
                                      AiName(mood.buddy).c_str(), bd);
                        }
                        float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
                        fwd = cosf(rel) * 250.0f;
                        side = -sinf(rel) * 250.0f;
                        return true;
                    }
                }
                else if (team == 1 && bd <= 220.0f && (fwd != 0 || side != 0))
                {
                    int nearSite = 0;
                    for (int i = 1; i < (int)ps_.sites.size(); i++)
                        if (Len(ps_.sites[i] - me) < Len(ps_.sites[nearSite] - me))
                            nearSite = i;
                    if (Len(ps_.sites[nearSite] - me) < Len(ps_.sites[nearSite] - Origin(mood.buddy)))
                    {
                        role = PLAN_LET_LEAD;
                        fwd *= 0.4f;
                        side *= 0.4f;
                        return true;
                    }
                }
                else if (team == 2)
                    return false;
            }
        }
    }
    if (team == 2)
    {
        if (b.siteRound != mood.roundStart)
        {
            std::vector<int> count(ps_.sites.size(), 0);
            for (auto& kv : g_pvpBots)
                if (kv.first != bot && Alive(kv.first) && kv.second.site >= 0 && kv.second.site < (int)count.size() &&
                    fabsf(kv.second.siteRound - mood.roundStart) < 5.0f)
                    count[kv.second.site]++;
            int best = 0;
            for (int i = 1; i < (int)count.size(); i++)
                if (count[i] < count[best] || (count[i] == count[best] && Len(ps_.sites[i] - me) < Len(ps_.sites[best] - me)))
                    best = i;
            b.siteRound = mood.roundStart;
            b.site = best;
            mood.roleLogged = false;
        }
        int site = b.site;
        int kind = (ps.archetype == PS_ANCHOR || ps.caution > 0.62f) ? PLAN_ANCHOR
                 : (ps.archetype == PS_RUSHER || ps.aggression > 0.68f) ? PLAN_INFO : PLAN_TO_SITE;
        float until = kind == PLAN_ANCHOR ? 55.0f + 10.0f * ps.patience : 30.0f;
        if (age > until)
            return false;
        if (kind == PLAN_ANCHOR)
        {
            for (const PvpDeathSpot& s : g_pvpDeathSpots[2])
                if (s.roundIdx == g_pvpRoundIdx && now - s.at < 10.0f && now >= s.at &&
                    Len2D(s.victimPos - ps_.sites[site]) > 900.0f)
                    return false;
        }
        V3 goal = ps_.sites[site];
        if (kind == PLAN_INFO && age < 18.0f)
        {
            V3 mid{};
            for (const V3& v : ps_.sites)
                mid = mid + v;
            mid = mid * (1.0f / ps_.sites.size());
            goal = mid + (ps_.tSpawn - mid) * 0.4f;
        }
        if (!mood.roleLogged)
        {
            mood.roleLogged = true;
            g_pvpRoles[kind]++;
            if (g_aiDebug)
                AiLog("pvp: '%s' (CT) round role: %s, site %d of %d (caution %.2f, aggression %.2f)", AiName(bot).c_str(),
                      g_pvpPlanNames[kind], site + 1, (int)ps_.sites.size(), ps.caution, ps.aggression);
        }
        role = kind;
        V3 wp;
        float arrive = kind == PLAN_ANCHOR ? 120.0f : 150.0f;
        int nav = PvpNextWaypoint(bot, st, me, goal, arrive, wp);
        if (nav < 0)
            return false;
        if (nav == 0)
        {
            if (kind == PLAN_TO_SITE || kind == PLAN_INFO)
                return false;
            fwd = side = 0;
            if (kind == PLAN_ANCHOR)
            {
                if (now - mood.anchorYawAt > 8.0f || mood.anchorYawAt < mood.roundStart)
                {
                    mood.anchorYaw = PvpSightYaw(bot, Eye(bot), YawOf(ps_.tSpawn - me));
                    mood.anchorYawAt = now;
                }
                holdYaw = mood.anchorYaw;
                holdAim = true;
                holdDuck = true;
                mood.holdingAngle = true;
            }
            return true;
        }
        float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
        fwd = cosf(rel) * 250.0f;
        side = -sinf(rel) * 250.0f;
        return true;
    }
    if (team == 1 && ps.archetype == PS_LURKER && age > 3.0f && age < 55.0f)
    {
        if (b.siteRound != mood.roundStart)
        {
            V3 mateAvg{};
            int mc = 0;
            PvpForPlayers(V3{ 0, 0, 0 }, 1e6f, [&](void* m) {
                if (m != bot && (F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) && Alive(m) && TeamOf(m) == 1)
                    mateAvg = mateAvg + Origin(m), mc++;
            });
            V3 ref = mc > 0 ? mateAvg * (1.0f / mc) : me;
            int farSite = 0;
            for (int i = 1; i < (int)ps_.sites.size(); i++)
                if (Len2D(ps_.sites[i] - ref) > Len2D(ps_.sites[farSite] - ref))
                    farSite = i;
            b.siteRound = mood.roundStart;
            b.site = farSite;
            mood.roleLogged = false;
        }
        role = PLAN_LURK;
        if (!mood.roleLogged)
        {
            mood.roleLogged = true;
            g_pvpRoles[PLAN_LURK]++;
            if (g_aiDebug)
                AiLog("pvp: '%s' (T Lurker) splits quietly toward site %d", AiName(bot).c_str(), b.site + 1);
        }
        V3 goal = ps_.sites[b.site];
        if (Len2D(goal - me) < 1100.0f && (now - mood.hitAt > 3.0f || mood.hitAt < 0))
            walkQuiet = true;
        V3 wp;
        int nav = PvpNextWaypoint(bot, st, me, goal, 220.0f, wp);
        if (nav < 0)
            return false;
        if (nav == 0)
        {
            if (now - mood.anchorYawAt > 8.0f || mood.anchorYawAt < mood.roundStart)
            {
                mood.anchorYaw = PvpSightYaw(bot, Eye(bot), YawOf(ps_.ctSpawn - me));
                mood.anchorYawAt = now;
            }
            fwd = side = 0;
            holdYaw = mood.anchorYaw;
            holdAim = true;
            mood.holdingAngle = true;
            return true;
        }
        float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
        fwd = cosf(rel) * 250.0f;
        side = -sinf(rel) * 250.0f;
        return true;
    }
    if (team == 1 && age < 45.0f && ps.caution > 0.55f && ps.archetype != PS_RUSHER && (fwd != 0 || side != 0))
    {
        int site = 0;
        for (int i = 1; i < (int)ps_.sites.size(); i++)
            if (Len(ps_.sites[i] - me) < Len(ps_.sites[site] - me))
                site = i;
        float mine = Len(ps_.sites[site] - me);
        bool first = true, bolder = false;
        PvpForPlayers(me, 900.0f, [&](void* m) {
            if (m == bot || !(F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) || !Alive(m) || TeamOf(m) != 1)
                return;
            if (Len(ps_.sites[site] - Origin(m)) < mine)
                first = false;
            if ((F<int>(Vars(m), EV_FLAGS) & FL_FAKECLIENT) && PersonalityOf(m).aggression > ps.aggression + 0.1f)
                bolder = true;
        });
        if (first && bolder)
        {
            role = PLAN_LET_LEAD;
            if (!mood.roleLogged)
            {
                mood.roleLogged = true;
                g_pvpRoles[PLAN_LET_LEAD]++;
                if (g_aiDebug)
                    AiLog("pvp: '%s' (T) lets a bolder teammate lead the entry (caution %.2f)", AiName(bot).c_str(), ps.caution);
            }
            fwd *= 0.4f;
            side *= 0.4f;
            return true;
        }
    }
    return false;
}

static std::unordered_map<long long, std::vector<int>> g_cornerGrid;
static int g_cornerLevel = -1;
static std::vector<float> g_cornerTeam[4];

static long long CornerCell(int cx, int cy)
{
    return ((long long)cx << 32) ^ (unsigned)cy;
}

static void CornerGridBuild()
{
    if (g_cornerLevel == g_nav.level)
        return;
    g_cornerLevel = g_nav.level;
    g_cornerGrid.clear();
    for (auto& t : g_cornerTeam)
        t.assign(g_navSpots.size(), -100.0f);
    for (size_t i = 0; i < g_navSpots.size(); i++)
        g_cornerGrid[CornerCell((int)floorf(g_navSpots[i].pos.x / 512.0f), (int)floorf(g_navSpots[i].pos.y / 512.0f))].push_back((int)i);
    Log("pvp control: %u hiding spots on %s for checking corners", (unsigned)g_navSpots.size(), g_nav.map.c_str());
}

static bool PvpCorner(void* bot, PvpMood& md, const Personality& ps, int team, V3 eye, float moveYaw, bool moving, float viewYaw,
                      float now, int tier, float dt, float& yaw, float& pitch)
{
    if (g_navSpots.empty())
        return false;
    CornerGridBuild();
    if (md.cornerRound != md.roundStart || md.cleared.size() != g_navSpots.size())
    {
        md.cornerRound = md.roundStart;
        md.cleared.assign(g_navSpots.size(), 0);
        md.cornerSpot = -1;
    }
    std::vector<float>& tc = g_cornerTeam[team >= 0 && team < 4 ? team : 0];
    if (tc.size() != g_navSpots.size())
        return false;
    if (md.cornerSpot >= 0 && md.cornerSpot < (int)g_navSpots.size())
    {
        if (now < md.cornerUntil && now >= md.cornerFrom)
        {
            V3 at = g_navSpots[md.cornerSpot].pos + V3{ 0, 0, 36 };
            float rate = (300.0f + 40.0f * tier) * dt, d = AngleDiff(YawOf(at - eye), md.cornerYaw);
            md.cornerYaw += d > rate ? rate : d < -rate ? -rate : d;
            yaw = md.cornerYaw;
            pitch = PitchOf(at - eye) * 0.7f;
            return true;
        }
        md.cleared[md.cornerSpot] = 1;
        tc[md.cornerSpot] = now;
        md.cornerSpot = -1;
        return false;
    }
    md.cornerSpot = -1;
    if (!moving || (now < md.nextCorner && now > md.nextCorner - 30.0f))
        return false;
    md.nextCorner = now + (1.2f - 0.6f * ps.caution) * (1.4f - 0.08f * tier) + (rand() % 30) / 100.0f;
    if (rand() % 100 >= 45 + 8 * tier)
        return false;
    int cx = (int)floorf(eye.x / 512.0f), cy = (int)floorf(eye.y / 512.0f);
    int best[2] = { -1, -1 };
    float bestScore[2] = { 1e9f, 1e9f };
    bool teamSkip = false;
    for (int gx = cx - 3; gx <= cx + 3; gx++)
        for (int gy = cy - 3; gy <= cy + 3; gy++)
        {
            auto it = g_cornerGrid.find(CornerCell(gx, gy));
            if (it == g_cornerGrid.end())
                continue;
            for (int idx : it->second)
            {
                const NavHideSpot& hs = g_navSpots[idx];
                V3 at = hs.pos + V3{ 0, 0, 36 };
                float dd = Len(at - eye);
                if (dd > 1200.0f || md.cleared[idx] || fabsf(hs.pos.z - (eye.z - 64.0f)) > 160.0f)
                    continue;
                if (dd < 150.0f)
                {
                    md.cleared[idx] = 1;
                    tc[idx] = now;
                    g_cornerPassed++;
                    continue;
                }
                if (fabsf(AngleDiff(YawOf(at - eye), moveYaw)) > 75.0f)
                    continue;
                if (now - tc[idx] < 8.0f && now >= tc[idx])
                {
                    teamSkip = true;
                    continue;
                }
                float score = dd * ((hs.flags & 1) ? 0.8f : 1.0f);
                if (score < bestScore[0])
                {
                    best[1] = best[0], bestScore[1] = bestScore[0];
                    best[0] = idx, bestScore[0] = score;
                }
                else if (score < bestScore[1])
                    best[1] = idx, bestScore[1] = score;
            }
        }
    g_cornerTeamSkips += teamSkip;
    for (int k = 0; k < 2; k++)
    {
        if (best[k] < 0)
            break;
        TraceResult tr;
        if (!Trace(eye, g_navSpots[best[k]].pos + V3{ 0, 0, 36 }, bot, 1, tr))
        {
            g_cornerBlocked++;
            continue;
        }
        md.cornerSpot = best[k];
        md.cornerFrom = now;
        md.cornerUntil = now + 0.35f + 0.35f * ps.caution + 0.15f * ps.patience;
        md.cornerYaw = viewYaw;
        g_cornerGlances++;
        if (g_aiDebug)
            AiLog("pvp: '%s' checks a corner %.0f u away (hiding spot %d%s)", AiName(bot).c_str(),
                  Len(g_navSpots[best[k]].pos - eye), best[k], (g_navSpots[best[k]].flags & 1) ? ", in cover" : "");
        break;
    }
    return false;
}

static void PvpHearStart(void* bot, PvpBot& b, void* enemy, PvpSeen& s, const Personality& ps, int team, V3 me, float now)
{
    PvpPlan& plan = b.plan;
    float hp = F<float>(Vars(bot), EV_HEALTH);
    bool hurt = hp < 40.0f, planted = !g_meBombs.empty();
    bool isDefuse = s.heardWhat && !strcmp(s.heardWhat, "defuse");
    bool respawn = PvpRespawnMode();
    if (respawn && !isDefuse && (hurt || Len(s.heardPos - me) > 1100.0f))
        return;
    bool trade = now < b.mood.tradeUntil;
    int kind;
    float planUntil = 0, escalateAt = 0;
    if (isDefuse)
    {
        bool bold = ps.aggression >= 0.55f || ps.archetype == PS_RUSHER || ps.caution < 0.45f;
        kind = bold ? PLAN_PUSH : PLAN_LISTEN;
        if (bold)
        {
            planUntil = now + 6.0f;
            escalateAt = planUntil + 1.0f;
        }
        else
        {
            escalateAt = now + 0.8f + 0.4f * ps.caution;
            planUntil = escalateAt + 5.0f;
        }
    }
    else
    {
        if (respawn)
            kind = PLAN_INVESTIGATE;
        else
        {
            kind = !hurt && !planted &&
                           (trade || (ps.archetype != PS_ANCHOR && (ps.aggression >= 0.55f || PsBold(ps) >= 0.2f)))
                 ? PLAN_INVESTIGATE : PLAN_LISTEN;
            if (kind == PLAN_INVESTIGATE && !trade)
            {
                int teamAlive = 0;
                PvpEnsurePlayers(now);
                for (const PvpPlayerSnap& pl : g_pvpSnap)
                    if (pl.team == team)
                        teamAlive++;
                int maxInv = teamAlive / 4;
                if (maxInv < 1)
                    maxInv = 1;
                int invCount = 0;
                for (auto& kv : g_pvpBots)
                {
                    const PvpPlan& op = kv.second.plan;
                    if (kv.first != bot && (op.kind == PLAN_INVESTIGATE || op.kind == PLAN_SEARCH || op.kind == PLAN_PUSH) &&
                        Alive(kv.first) && !PvpFfa() && TeamOf(kv.first) == team && Len(op.spot - s.heardPos) < 500.0f)
                    {
                        invCount++;
                        if (invCount >= maxInv)
                        {
                            kind = PLAN_LISTEN;
                            break;
                        }
                    }
                }
            }
        }
        if (kind == PLAN_INVESTIGATE && !respawn)
        {
            std::vector<V3> path;
            float straight = Len(s.heardPos - me), len = 0;
            if (FindPath(me, s.heardPos, path) && path.size() >= 2)
                for (size_t k = 1; k < path.size(); k++)
                    len += Len(path[k] - path[k - 1]);
            if (len <= 0 || len > 2.5f * straight + 600.0f || Len(path.back() - s.heardPos) > 200.0f)
                kind = PLAN_LISTEN;
        }
        if (kind == PLAN_LISTEN && !respawn && now - b.mood.roundStart < 12.0f && Len(s.heardPos - me) > 900.0f)
            return;
        float len = respawn ? 3.5f + 2.5f * ps.aggression
                  : kind == PLAN_INVESTIGATE ? 4.0f + 4.0f * ps.aggression : 3.0f + 4.0f * ps.patience;
        planUntil = now + (len > 10.0f ? 10.0f : len);
        bool stays = !respawn && (hurt || planted || ps.caution > 0.6f);
        escalateAt = kind == PLAN_LISTEN && !stays ? now + 1.5f + 2.0f * ps.patience : planUntil + 1.0f;
        if (escalateAt < planUntil + 1.0f && escalateAt + 2.5f > planUntil)
            planUntil = escalateAt + 2.5f;
    }
    plan = PvpPlan();
    plan.enemy = enemy;
    plan.spot = s.heardPos;
    plan.since = now;
    plan.defuse = isDefuse;
    plan.kind = kind;
    plan.until = planUntil;
    plan.escalateAt = escalateAt;
    plan.nextPeek = now + 0.6f + (rand() % 80) / 100.0f;
    g_pvpPlans[kind]++;
    if (g_aiDebug)
        AiLog("pvp: '%s' hears %s ('%s', %.0f u%s): %s (aggression %.2f, caution %.2f)", AiName(bot).c_str(), s.heardWhat,
              AiName(enemy).c_str(), Len(s.heardPos - me), s.heardFromMate ? ", called out" : "", g_pvpPlanNames[kind],
              ps.aggression, ps.caution);
    if (ps.teamwork >= 0.6f && !s.heardFromMate && !PvpFfa())
    {
        int told = 0;
        PvpForPlayers(me, 1200.0f, [&](void* m) {
            if (m == bot || !(F<int>(Vars(m), EV_FLAGS) & FL_FAKECLIENT) || !Alive(m) || TeamOf(m) != team)
                return;
            PvpSeen& ms = PvpOf(m).seen[enemy];
            if (ms.spotted || now - ms.heardAt < 1.0f)
                return;
            ms.heardAt = now;
            ms.heardPos = s.heardPos;
            ms.heardWhat = s.heardWhat;
            ms.heardFromMate = true;
            told++;
        });
        if (told)
        {
            g_pvpCallouts++;
            if (g_aiDebug)
                AiLog("pvp: '%s' calls out '%s' to %d teammate(s)", AiName(bot).c_str(), AiName(enemy).c_str(), told);
        }
    }
}

static bool PvpSearchStart(void* bot, PvpBot& b, const Personality& ps, V3 me, float lookYaw, float now, int tier, const char* why)
{
    PvpPlan& plan = b.plan;
    PvpMood& md = b.mood;
    if (plan.searches || ps.caution > 0.6f || plan.kind == PLAN_SEARCH || !g_meBombs.empty() || now < md.nextSearch)
        return false;
    md.nextSearch = now + 15.0f;
    int searches = plan.searches + 1;
    void* enemy = plan.enemy;
    V3 spot = plan.spot;
    plan = PvpPlan();
    plan.kind = PLAN_SEARCH;
    plan.enemy = enemy;
    plan.spot = spot;
    plan.since = now;
    plan.searches = searches;
    plan.searchYaw = Len2D(spot - me) > 120.0f ? YawOf(spot - me) : lookYaw;
    float len = (1.5f + 2.5f * ps.patience) * (tier >= 2 ? 1.0f : 0.6f);
    plan.until = now + len;
    plan.escalateAt = plan.until + 1.0f;
    g_pvpPlans[PLAN_SEARCH]++;
    if (g_aiDebug)
        AiLog("pvp: '%s' searches round where '%s' was (%s, %.1f s)", AiName(bot).c_str(), AiName(enemy).c_str(), why, len);
    return true;
}

static float PvpSearchYaw(const PvpPlan& plan, float now)
{
    static const float offs[] = { 0.0f, -60.0f, 60.0f, 0.0f };
    int i = (int)((now - plan.since) / 0.8f) % 4;
    return plan.searchYaw + offs[i];
}

static bool PvpCoverPoint(void* bot, V3 me, V3 threat, V3& out)
{
    if (g_nav.areas.empty())
        return false;
    struct Cand
    {
        float d;
        V3 c;
    };
    std::vector<Cand> cands;
    float threatD = Len(me - threat);
    for (const NavArea& a : g_nav.areas)
    {
        V3 c = a.center + V3{ 0, 0, 36 };
        float d = Len2D(c - me);
        if (d < 60.0f || d > 450.0f || fabsf(c.z - me.z) > 100.0f)
            continue;
        if (Len(c - threat) < threatD - 100.0f)
            continue;
        cands.push_back({ d, c });
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.d < y.d; });
    size_t lim = cands.size() < 8 ? cands.size() : 8;
    for (size_t i = 0; i < lim; i++)
    {
        TraceResult tr;
        if (Trace(threat, cands[i].c + V3{ 0, 0, 10 }, bot, 1, tr) || tr.flFraction > 0.95f)
            continue;
        out = cands[i].c;
        return true;
    }
    return false;
}

static bool PvpRespawnUnstick(void* bot, BotState& st, PvpMood& md, unsigned char* v, int team, V3 me, float now,
                              float& fwd, float& side, float viewYaw)
{
    int flags = F<int>(v, EV_FLAGS);
    if ((flags & FL_FROZEN) || F<float>(v, EV_MAXSPEED) <= 1.0f)
    {
        md.idleSince = -100;
        md.roamUntil = 0;
        return false;
    }
    if (md.idleSince < -50.0f || Len2D(me - md.idlePos) > 48.0f)
    {
        md.idlePos = me;
        md.idleSince = now;
    }
    if (now < md.roamUntil)
    {
        if (Len2D(me - md.roamGoal) < 200.0f)
        {
            md.roamUntil = 0;
            md.idlePos = me;
            md.idleSince = now;
            return false;
        }
        V3 wp;
        int nav = PvpNextWaypoint(bot, st, me, md.roamGoal, 160.0f, wp);
        if (nav != 1)
        {
            md.roamUntil = 0;
            md.idlePos = me;
            md.idleSince = now;
            return false;
        }
        float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
        fwd = cosf(rel) * 250.0f;
        side = -sinf(rel) * 250.0f;
        return true;
    }
    float speed = sqrtf(fwd * fwd + side * side);
    if (speed >= 30.0f && now - md.idleSince < 3.0f)
        return false;
    if (now - md.idleSince < 3.0f)
        return false;

    PvpEnsurePlayers(now);
    bool ffa = PvpFfa();
    V3 goal{};
    float bestD = 1e9f;
    for (const PvpPlayerSnap& es : g_pvpSnap)
    {
        if (!es.alive || es.edict == bot)
            continue;
        if (!ffa && (es.team <= 0 || es.team == team))
            continue;
        float d = Len(es.origin - me);
        if (d < bestD)
        {
            bestD = d;
            goal = es.origin;
        }
    }
    if (bestD >= 1e8f && g_nav.ok && !g_nav.areas.empty())
    {
        for (int tries = 0; tries < 8; tries++)
        {
            V3 c = g_nav.areas[rand() % g_nav.areas.size()].center + V3{ 0, 0, 36 };
            if (Len2D(c - me) > 600.0f)
            {
                goal = c;
                bestD = Len(c - me);
                break;
            }
        }
    }
    if (bestD >= 1e8f)
        return false;
    md.roamGoal = goal;
    md.roamUntil = now + 6.0f;
    V3 wp;
    if (PvpNextWaypoint(bot, st, me, md.roamGoal, 160.0f, wp) != 1)
    {
        md.roamUntil = 0;
        md.idlePos = me;
        md.idleSince = now;
        return false;
    }
    float rel = (WalkYaw(bot, me, YawOf(wp - me), 40.0f) - viewYaw) / RAD;
    fwd = cosf(rel) * 250.0f;
    side = -sinf(rel) * 250.0f;
    return true;
}

static bool PvpPlanMove(void* bot, BotState& st, PvpBot& b, const Personality& ps, int team, V3 me, float now,
                        float& moveYaw, bool& still, bool& duck, bool& walkQuiet)
{
    PvpPlan& plan = b.plan;
    still = false;
    duck = false;
    walkQuiet = false;
    b.mood.holdingAngle = false;
    if (!g_meBombs.empty() && !plan.defuse)
        return false;
    if (plan.kind == PLAN_WAIT)
    {
        for (auto& kv : g_pvpBots)
        {
            const PvpPlan& op = kv.second.plan;
            if (kv.first != bot && (op.kind == PLAN_PUSH || op.kind == PLAN_FLANK || op.kind == PLAN_INVESTIGATE) &&
                Alive(kv.first) && !PvpFfa() && TeamOf(kv.first) == team && Len(Origin(kv.first) - me) < 900.0f &&
                Len(op.spot - plan.spot) < 600.0f)
            {
                plan.kind = PLAN_FOLLOW;
                plan.follow = kv.first;
                g_pvpPlans[PLAN_FOLLOW]++;
                if (g_aiDebug)
                    AiLog("pvp: '%s' follows '%s' in", AiName(bot).c_str(), AiName(kv.first).c_str());
                break;
            }
        }
    }
    if (plan.kind == PLAN_FOLLOW)
    {
        auto f = g_pvpBots.find(plan.follow);
        if (!plan.follow || !Alive(plan.follow) || f == g_pvpBots.end() ||
            (f->second.plan.kind != PLAN_PUSH && f->second.plan.kind != PLAN_FLANK && f->second.plan.kind != PLAN_INVESTIGATE))
            plan.kind = PLAN_HOLD;
    }
    if ((plan.kind == PLAN_HOLD || plan.kind == PLAN_WAIT || plan.kind == PLAN_LISTEN) && now >= plan.escalateAt &&
        plan.escalateAt < plan.until)
    {
        if (plan.kind == PLAN_LISTEN)
        {
            if (g_aiDebug)
                AiLog("pvp: '%s' listened %.1f s, now %s", AiName(bot).c_str(), now - plan.since,
                      plan.defuse ? "pushes defuse" : "goes to see");
            int nextKind = plan.defuse ? PLAN_PUSH : PLAN_INVESTIGATE;
            g_pvpPlans[nextKind]++;
            g_pvpEscalations++;
            plan.kind = nextKind;
            plan.until = now + (plan.defuse ? 5.0f : 4.0f + 4.0f * ps.aggression);
            st.path.clear();
        }
        else
        {
            if (g_aiDebug)
                AiLog("pvp: '%s' %s %.1f s, now pushes where '%s' was", AiName(bot).c_str(), plan.kind == PLAN_HOLD ? "held" : "waited",
                      now - plan.since, AiName(plan.enemy).c_str());
            g_pvpPlans[PLAN_PUSH]++;
            g_pvpEscalations++;
            plan.kind = PLAN_PUSH;
            plan.until = now + 4.0f + 4.0f * ps.aggression;
            plan.prefireLeft = 0;
            st.path.clear();
        }
    }
    if (plan.kind == PLAN_SEARCH)
    {
        if (Len2D(me - plan.spot) < 200.0f)
        {
            still = true;
            return true;
        }
    }
    else if (plan.kind == PLAN_HOLD || plan.kind == PLAN_WAIT || plan.kind == PLAN_LISTEN)
    {
        if (ps.archetype == PS_ANCHOR || ps.caution > 0.6f || F<float>(Vars(bot), EV_HEALTH) < 40.0f)
        {
            still = true;
            duck = true;
            if (ps.archetype == PS_ANCHOR)
                b.mood.holdingAngle = true;
            return true;
        }
        if (now >= plan.nextPeek && now >= plan.peekUntil + 0.25f)
        {
            plan.peekSide = rand() % 2 ? 1.0f : -1.0f;
            plan.peekUntil = now + 0.25f;
            plan.nextPeek = plan.peekUntil + 0.25f + 0.8f + (rand() % 100) / 100.0f;
        }
        if (now < plan.peekUntil)
            moveYaw = ClearYaw(bot, me, st.yaw + 90.0f * plan.peekSide, 64.0f);
        else if (now < plan.peekUntil + 0.25f)
            moveYaw = ClearYaw(bot, me, st.yaw - 90.0f * plan.peekSide, 64.0f);
        else
            still = true;
        return true;
    }
    V3 goal = plan.spot;
    float arrive = 90.0f;
    if (plan.kind == PLAN_FOLLOW)
    {
        V3 lead = Origin(plan.follow);
        V3 back = me - lead;
        back.z = 0;
        float d = Len2D(back);
        goal = d > 1.0f ? lead + back * (120.0f / d) : lead;
        arrive = 60.0f;
    }
    else if (plan.kind == PLAN_FLANK && !plan.viaDone)
    {
        goal = plan.via;
        arrive = 120.0f;
        if (Len2D(me - plan.via) < arrive)
            plan.viaDone = true;
    }
    if (ps.archetype == PS_LURKER && (plan.kind == PLAN_FLANK || plan.kind == PLAN_INVESTIGATE) &&
        Len2D(me - plan.spot) < 1100.0f && (now - b.mood.hitAt > 3.0f || b.mood.hitAt < 0))
        walkQuiet = true;
    V3 wp;
    int nav = PvpNextWaypoint(bot, st, me, goal, arrive, wp);
    if (nav < 0)
    {
        PvpPlanEnd(bot, plan, "no path or stuck");
        st.path.clear();
        return false;
    }
    if (nav == 0)
    {
        if (plan.kind == PLAN_PUSH || plan.kind == PLAN_INVESTIGATE || (plan.kind == PLAN_FLANK && plan.viaDone))
        {
            if (!PvpSearchStart(bot, b, ps, me, st.yaw, now, PvpTier(bot), "at the spot, nobody there"))
            {
                PvpPlanEnd(bot, plan, "at the spot, nobody there");
                return false;
            }
            still = true;
            return true;
        }
        still = true;
        return true;
    }
    moveYaw = WalkYaw(bot, me, YawOf(wp - me), 40.0f);
    return true;
}

static float PvpDeathAreaCost(int area)
{
    if ((g_pvpCarefulTeam != 1 && g_pvpCarefulTeam != 2) || area < 0)
        return 0.0f;
    const auto& costs = g_pvpDeathAreaCost[g_pvpCarefulTeam];
    if (area < (int)costs.size() && costs[area] > 0.0f)
    {
        if (!g_pvpDeathAvoidCounted)
        {
            g_pvpDeathAvoidCounted = true;
            g_pvpDeathAvoids++;
        }
        return costs[area];
    }
    return 0.0f;
}

static bool PvpDeathSpotPreAim(void* bot, PvpMood& md, const Personality& ps, int team, V3 eye, float mvYaw, float curYaw,
                               float now, int tier, float dt, float& yaw, float& pitch, bool& slowDown)
{
    slowDown = false;
    if (team != 1 && team != 2)
        return false;
    auto& spots = g_pvpDeathSpots[team];
    if (spots.empty())
        return false;
    if (md.deathSpotRound != md.roundStart)
    {
        md.deathSpotRound = md.roundStart;
        md.deathCleared.clear();
        md.deathSpotId = -1;
    }
    auto findSpot = [&](int id) -> const PvpDeathSpot* {
        for (const PvpDeathSpot& s : spots)
            if (s.id == id && g_pvpRoundIdx - s.roundIdx < 3)
                return &s;
        return nullptr;
    };
    auto aimStep = [&](const V3& killerPos) {
        V3 to = killerPos - eye;
        float rate = (240.0f + 40.0f * tier) * dt, d = AngleDiff(YawOf(to), md.deathSpotYaw);
        md.deathSpotYaw += d > rate ? rate : d < -rate ? -rate : d;
        yaw = md.deathSpotYaw;
        pitch = PitchOf(to) * 0.7f;
        slowDown = true;
    };
    if (md.deathSpotId > 0)
    {
        const PvpDeathSpot* cur = findSpot(md.deathSpotId);
        if (cur && now < md.deathSpotUntil && now >= md.deathSpotFrom && Len2D(eye - cur->victimPos) > 110.0f)
        {
            aimStep(cur->killerPos);
            return true;
        }
        if (cur)
        {
            if (!PvpDeathClearedHas(md.deathCleared, cur->id))
                md.deathCleared.push_back(cur->id);
        }
        md.deathSpotId = -1;
    }
    if (now < md.nextDeathScan && now > md.nextDeathScan - 30.0f)
        return false;
    md.nextDeathScan = now + 0.25f;
    const PvpDeathSpot* best = nullptr;
    float bestD = 450.0f;
    for (const PvpDeathSpot& s : spots)
    {
        if (g_pvpRoundIdx - s.roundIdx >= 3 || PvpDeathClearedHas(md.deathCleared, s.id))
            continue;
        if (fabsf(s.victimPos.z - eye.z) > 160.0f)
            continue;
        float d = Len2D(s.victimPos - eye);
        if (d > bestD)
            continue;
        if (fabsf(AngleDiff(YawOf(s.killerPos - eye), mvYaw)) > 115.0f)
            continue;
        best = &s;
        bestD = d;
    }
    if (!best)
        return false;
    md.deathSpotId = best->id;
    md.deathSpotFrom = now;
    md.deathSpotUntil = now + 1.2f + 0.6f * ps.caution;
    md.deathSpotYaw = curYaw;
    aimStep(best->killerPos);
    g_pvpDeathPreAims++;
    if (g_aiDebug)
        AiLog("pvp: '%s' slows down and pre-aims death spot #%d (%.0f u)", AiName(bot).c_str(), best->id, bestD);
    return true;
}
