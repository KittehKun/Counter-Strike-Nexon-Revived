// Perception (sight, light, smoke occlusion, hearing), trade tracking, and callouts.

static float PvpSpotTime(const PvpPlayerSnap& es, float dist, const Personality& ps, bool& dark, int& light)
{
    float t = 0.09f + (dist > 2500.0f ? 1.0f : dist / 2500.0f) * 0.42f;
    if (Len2D(es.vel) < 40.0f)
        t *= 1.25f; // standing still
    if (es.firing)
        t *= 0.45f; // firing: muzzle flash and noise
    dark = false;
    light = -1;
    if (!es.isBot)
    {
        light = F<int>(Vars(es.edict), 0x134); // pev->light_level
        if (light >= 0 && light <= 255)
        {
            g_pvpLightMin = (std::min)(g_pvpLightMin, light);
            g_pvpLightMax = (std::max)(g_pvpLightMax, light);
            if (light < 40)
            {
                dark = true;
                t *= 1.35f;
            }
        }
    }
    return t * (1.25f - 0.5f * ps.reaction);
}

static bool PvpHear(void* bot, const PvpPlayerSnap& es, PvpSeen& s, float dist, bool los, int tier, float now)
{
    const char* what = nullptr;
    float range = 0;
    bool defusing = !g_meBombs.empty() && TeamOf(bot) == 1 && es.team == 2 &&
                    (F<int>(Vars(es.edict), PVP_EV_BUTTON) & PVP_IN_USE) &&
                    Len2D(es.origin - g_meBombs[0].at) < 140.0f;
    if (defusing)
        what = "defuse", range = los ? 1100.0f : 900.0f;
    else if (es.firing)
        what = "gunfire", range = 2000.0f;
    else if (Len2D(es.vel) > 150.0f && (es.flags & FL_ONGROUND) && !(es.flags & FL_DUCKING))
        what = "footsteps", range = 1100.0f;
    if (!what)
        return false;
    if (!los && !defusing)
        range *= 0.5f;
    V3 myVel = Vec((float*)(Vars(bot) + EV_VELOCITY));
    if (Len2D(myVel) > 150.0f)
        range *= 0.75f;
    if (F<float>(Vars(bot), EV_HEALTH) < 40.0f)
        range *= 0.85f;
    range *= 0.8f + 0.05f * tier;
    if (dist > range)
        return false;
    bool fresh = now - s.heardAt > 1.0f;
    s.heardAt = now;
    if (defusing)
        s.heardPos = g_meBombs[0].at + V3{ 0, 0, 24 };
    else
    {
        float err = (std::max)(40.0f, dist * (0.25f - 0.02f * tier));
        float a = (rand() % 6283) / 1000.0f, r = err * (rand() % 1001) / 1000.0f;
        s.heardPos = es.aimPt + V3{ cosf(a) * r, sinf(a) * r, 0 };
    }
    s.heardWhat = what;
    s.heardFromMate = false;
    if (fresh && (what[0] == 'g' || what[0] == 'f'))
        (what[0] == 'g' ? g_pvpHeardShots : g_pvpHeardSteps)++;
    return true;
}

static void PvpTradeWatch(float now)
{
    if (now < g_pvpTradeAt && now > g_pvpTradeAt - 2.0f)
        return;
    g_pvpTradeAt = now + 0.25f;
    std::vector<void*> died;
    PvpForPlayers(V3{ 0, 0, 0 }, 1e6f, [&](void* e) {
        if (!(F<int>(Vars(e), EV_FLAGS) & FL_CLIENT))
            return;
        bool alive = Alive(e);
        PvpBot& pb = PvpOf(e);
        if (pb.aliveSet && pb.alive && !alive)
            died.push_back(e);
        pb.alive = alive;
        pb.aliveSet = true;
    });
    if (PvpFfa())
        return;
    for (void* victim : died)
    {
        g_pvpDeaths++;
        int team = TeamOf(victim);
        V3 at = Origin(victim);
        void* killer = nullptr;
        PvpBot& vb = PvpOf(victim);
        if (vb.view.about && Alive(vb.view.about) && TeamOf(vb.view.about) != team && now - vb.view.at < 1.0f)
            killer = vb.view.about;
        if (!killer)
        {
            float best = 2000.0f;
            PvpForPlayers(at, 2000.0f, [&](void* e) {
                if (!(F<int>(Vars(e), EV_FLAGS) & FL_CLIENT) || !Alive(e) || TeamOf(e) == team || TeamOf(e) <= 0)
                    return;
                TraceResult tr;
                float d = Len(Origin(e) - at);
                if (d < best && (Trace(Eye(e), at, e, 1, tr) || tr.flFraction > 0.95f))
                    best = d, killer = e;
            });
        }
        if (!killer)
            continue;
        if (team == 1 || team == 2)
        {
            auto& spots = g_pvpDeathSpots[team];
            spots.erase(std::remove_if(spots.begin(), spots.end(),
                                       [](const PvpDeathSpot& s) { return g_pvpRoundIdx - s.roundIdx >= 3; }),
                        spots.end());
            V3 kPos = AimPoint(killer);
            int dArea = AreaAt(at);
            int id = ++g_pvpNextDeathSpotId;
            spots.push_back(PvpDeathSpot{ at, kPos, dArea, g_pvpRoundIdx, id, now });
            if (spots.size() > 24)
                spots.erase(spots.begin());
            PvpRebuildDeathAreaCost(team);
            if (g_aiDebug)
                AiLog("pvp: death spot #%d for team %d at (%.0f %.0f %.0f), killer at (%.0f %.0f %.0f)", id, team, at.x,
                      at.y, at.z, kPos.x, kPos.y, kPos.z);
        }
        int sent = 0;
        PvpForPlayers(at, 1200.0f, [&](void* m) {
            if (m == victim || !(F<int>(Vars(m), EV_FLAGS) & FL_FAKECLIENT) || !Alive(m) || TeamOf(m) != team)
                return;
            const Personality& mp = PersonalityOf(m);
            float mhp = F<float>(Vars(m), EV_HEALTH);
            bool isSupport = mp.archetype == PS_SUPPORT && mhp >= 30.0f;
            bool isTeam = mp.teamwork >= 0.5f && Len(Origin(m) - at) <= 1000.0f && mhp >= 40.0f;
            if (!isSupport && !isTeam)
                return;
            PvpBot& mb = PvpOf(m);
            PvpSeen& ms = mb.seen[killer];
            ms.heardAt = now;
            ms.heardPos = AimPoint(killer);
            ms.heardWhat = "trade";
            ms.heardFromMate = true;
            mb.mood.tradeUntil = now + (mp.archetype == PS_SUPPORT ? 3.0f : 2.0f);
            mb.mood.nextHearPlan = 0;
            sent++;
        });
        if (sent)
        {
            g_pvpTrades++;
            if (g_aiDebug)
                AiLog("pvp: '%s' died: %d teammate(s) go after '%s' (a trade)", AiName(victim).c_str(), sent, AiName(killer).c_str());
        }
    }
}

static void PvpUpdatePerception(void* bot, PvpBot& b, const Personality& ps, int team, int slot, V3 eye, float viewYawNow, float now,
                                float dt, int tier, void*& target, bool& unnoticed, void*& noticing)
{
    target = nullptr;
    unnoticed = false;
    noticing = nullptr;
    float targetScore = 1e9f;
    float noticingAware = -1;
    PvpMood& look = b.mood;
    auto& seen = b.seen;

    PvpEnsurePlayers(now);
    int nPlayers = (int)g_pvpSnap.size();
    float scanInterval = look.scanTarget ? 0.08f : (nPlayers > 24 ? 0.16f : nPlayers > 14 ? 0.12f : 0.08f);
    if (look.lastScanAt < -50.0f)
        look.lastScanAt = now - (slot & 7) * (scanInterval / 8.0f);
    float sdt = now - look.lastScanAt;
    bool lostTarget = look.scanTarget && (!Alive(look.scanTarget) || !PvpIsEnemy(bot, look.scanTarget, team));
    bool doScan = sdt >= scanInterval || sdt < 0 || lostTarget;
    if (!doScan)
    {
        target = look.scanTarget;
        unnoticed = look.scanUnnoticed;
        noticing = look.scanNoticing;
        return;
    }

    double lookStart = PerfNow();
    sdt = sdt < 0 || sdt > 0.25f ? dt : sdt;
    look.lastScanAt = now;

    bool ffa = PvpFfa();
    for (const PvpPlayerSnap& es : g_pvpSnap)
    {
        void* e = es.edict;
        if (!es.alive || e == bot)
            continue;
        if (!ffa && (es.team <= 0 || es.team == team))
            continue;
        V3 dAim = es.aimPt - eye;
        float distSq = dAim.x * dAim.x + dAim.y * dAim.y + dAim.z * dAim.z;
        if (distSq > 3500.0f * 3500.0f)
            continue;
        PvpSeen& s = seen[e];
        TraceResult tr;
        V3 at = es.aimPt;
        bool tracking = s.spotted && now - s.lastSeen < 0.5f;
        float off = fabsf(AngleDiff(YawOf(at - eye), viewYawNow));
        bool inView = off < (tracking ? 120.0f : 75.0f) && now >= look.blindUntil;
        float pdt = sdt;
        if (inView && !s.spotted && s.aware <= 0.0f && distSq > 1200.0f * 1200.0f)
        {
            float since = now - s.lookedAt;
            if (since >= 0.0f && since < 0.25f)
                continue;
            pdt = since > 0.3f || since < 0.0f ? sdt : since;
        }
        if (inView)
            s.lookedAt = now;

        auto clearOfSmoke = [&](V3 pt) {
            return (Trace(eye, pt, bot, 1, tr) || tr.pHit == e) && !PvpSmokeBlocks(eye, pt, now);
        };
        bool los = inView && clearOfSmoke(at);
        if (inView && !los && (distSq < 1400.0f * 1400.0f || tracking))
        {
            V3 head = es.eye, legs = es.origin - V3{ 0, 0, 22 };
            if (clearOfSmoke(head))
                los = true, at = head;
            else if (clearOfSmoke(legs))
                los = true, at = legs;
        }

        float dist = sqrtf(distSq);
        if (los)
        {
            dist = Len(at - eye);
            if (s.since < 0 || now - s.lastSeen > 1.0f)
                s.since = now;
            bool dark;
            int light;
            float spot = PvpSpotTime(es, dist, ps, dark, light) * PvpSpotScale(tier);
            if (now - s.heardAt < 2.0f)
                spot *= 0.6f;
            if (look.holdingAngle && off < 25.0f)
                spot *= 0.65f;
            float minSpot = 0.07f * PvpSpotScale(tier);
            if (spot < minSpot)
                spot = minSpot;
            s.spotTime = spot;
            if (!s.spotted)
            {
                s.aware += pdt / (spot > 0.05f ? spot : 0.05f);
                if (s.aware >= 1.0f)
                {
                    s.aware = 1.0f;
                    s.spotted = true;
                    if (!ffa && ps.teamwork >= 0.5f && now - s.calledAt > 3.0f)
                    {
                        s.calledAt = now;
                        int told = 0;
                        V3 where = at;
                        PvpForPlayers(eye, 1500.0f, [&](void* m) {
                            if (m == bot || !(F<int>(Vars(m), EV_FLAGS) & FL_FAKECLIENT) || !Alive(m) || TeamOf(m) != team)
                                return;
                            PvpSeen& ms = PvpOf(m).seen[e];
                            if (ms.spotted || now - ms.heardAt < 1.0f)
                                return;
                            ms.heardAt = now;
                            ms.heardPos = where;
                            ms.heardWhat = "a callout";
                            ms.heardFromMate = true;
                            told++;
                        });
                        if (told)
                        {
                            g_pvpSpotCallouts++;
                            if (g_aiDebug)
                                AiLog("pvp: '%s' calls out '%s' on sight to %d teammate(s)", AiName(bot).c_str(), AiName(e).c_str(), told);
                        }
                    }
                    g_pvpSpots++;
                    g_pvpSpotSum += now - s.since;
                    g_pvpDark += dark;
                    if (g_aiDebug)
                    {
                        char lt[32] = "";
                        if (light >= 0)
                            snprintf(lt, sizeof(lt), ", light %d", light);
                        AiLog("pvp: '%s' spots '%s' after %.2f s (%.0f u%s%s; reaction %.2f)", AiName(bot).c_str(), AiName(e).c_str(),
                              now - s.since, dist, dark ? ", in the dark" : "", lt, ps.reaction);
                    }
                }
            }
            s.lastSeen = now;
            s.lastPos = at;
            if (s.spotted)
            {
                V3 toMe = Center(bot) - es.eye;
                float l = Len(toMe);
                float aimDot = l > 1.0f ? (es.fwd.x * toMe.x + es.fwd.y * toMe.y + es.fwd.z * toMe.z) / l : 0.0f;
                if (es.firing && aimDot > 0.996f)
                    look.supp += sdt * 1.2f * (1.0f - 0.4f * ps.aggression) * (1.3f - 0.08f * tier);

                // Threat-based target priority scaled by difficulty tier (lower score = higher priority).
                float aw = tier / 7.0f;
                float score = dist;
                if (aimDot > 0.96f)
                    score *= es.firing ? (0.85f - 0.35f * aw) : (0.95f - 0.23f * aw);
                else if (es.firing)
                    score *= 0.95f - 0.13f * aw;
                score *= 1.0f + (off / 90.0f) * (0.45f - 0.15f * aw);
                if (tier >= 4 && es.health < 35.0f)
                    score *= 0.88f;
                if (e == look.scanTarget)
                    score *= 0.75f + 0.13f * aw;
                if (score < targetScore)
                {
                    targetScore = score;
                    target = e;
                }
            }
            else
            {
                unnoticed = true;
                if (s.aware > noticingAware)
                {
                    noticingAware = s.aware;
                    noticing = e;
                }
            }
        }
        else
        {
            if (distSq <= 2200.0f * 2200.0f)
                PvpHear(bot, es, s, dist, false, tier, now);
            if (!s.spotted)
                s.aware = (std::max)(0.0f, s.aware - sdt * 0.5f);
            else if (now - s.lastSeen > (2.5f + 4.0f * ps.patience) * PvpMemoryScale(tier))
            {
                s.spotted = false;
                s.aware = 0;
                if (g_aiDebug)
                    AiLog("pvp: '%s' forgets where '%s' was", AiName(bot).c_str(), AiName(e).c_str());
            }
        }
    }

    look.scanTarget = target;
    look.scanUnnoticed = unnoticed;
    look.scanNoticing = noticing;
    double lt = PerfNow() - lookStart;
    g_pvpT[2] += lt;
    g_pvpT[3] -= lt;
}
