// Combat, mood updates, grenade reactions, cover/footwork, main control loop, and debug overlay/console commands.

static int PvpClip(void* bot)
{
    __try
    {
        unsigned char* p = (unsigned char*)PrivateOf(bot);
        unsigned char* w = p ? ItemHandle(p + PLAYER_ACTIVE_ITEM) : nullptr;
        return w ? *(int*)(w + 0x160) : -1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
}

static void PvpUpdateMoodAndSupply(void* bot, BotState& st, PvpBot& b, unsigned char* v, Personality& ps, int team, V3 eye,
                                   int known, int tier, float now, float dt)
{
    PvpMood& mood = b.mood;
    float hp = F<float>(v, EV_HEALTH);
    if (mood.hp >= 0 && hp < mood.hp - 0.5f)
    {
        mood.hitAt = now;
        mood.supp += 0.3f * (1.3f - 0.08f * tier);
        float k = 2.0f + 3.0f * (mood.supp > 1.0f ? 1.0f : mood.supp);
        st.flickYaw += ((rand() % 2001) / 1000.0f - 1.0f) * k;
        st.flickPitch -= k * 0.5f;
        g_pvpFlinches++;
    }
    if (mood.lastCmd > 0 && now - mood.lastCmd > 3.0f && mood.hp >= 0 && mood.hp < 50.0f)
    {
        mood.tilt = (std::min)(1.0f, mood.tilt + 0.15f);
        if (g_aiDebug)
            AiLog("pvp: '%s' died: tilt %.2f", AiName(bot).c_str(), mood.tilt);
    }
    mood.lastCmd = now;
    V3 here = Origin(bot);
    if (mood.roundStart < 0 || Len(here - mood.lastPos) > 400.0f)
    {
        mood.roundStart = now;
        mood.roleLogged = false;
        mood.postPlantLogged = false;
        mood.hasPostPlantSpot = false;
        PvpMaybeAdvanceRound(now);
    }
    mood.lastPos = here;
    PvpNadeSupply(bot, mood, ps, tier, now);
    if (mood.lastFireTarget && !Alive(mood.lastFireTarget) && now - mood.lastFiredAt < 1.0f)
    {
        mood.confidence = (std::min)(1.0f, mood.confidence + 0.1f);
        g_pvpKills++;
        if (g_aiDebug)
            AiLog("pvp: '%s' got '%s': confidence %.2f", AiName(bot).c_str(), AiName(mood.lastFireTarget).c_str(), mood.confidence);
        mood.lastFireTarget = nullptr;
    }
    float fade = expf(-dt / 60.0f);
    mood.confidence *= fade;
    mood.tilt *= fade;
    mood.hp = hp;
    mood.supp -= dt * 0.4f;
    mood.supp = PsClamp(mood.supp);
    if (mood.supp > 0.5f && !mood.suppressed)
    {
        mood.suppressed = true;
        g_pvpSuppressions++;
        if (g_aiDebug)
            AiLog("pvp: '%s' is suppressed (%.2f)", AiName(bot).c_str(), mood.supp);
    }
    else if (mood.supp < 0.25f)
        mood.suppressed = false;

    if (now - mood.matesAt > 0.5f || now < mood.matesAt)
    {
        mood.matesAt = now;
        mood.mates = 0;
        PvpForPlayers(eye, 800.0f, [&](void* m) {
            if (m != bot && (F<int>(Vars(m), EV_FLAGS) & FL_CLIENT) && Alive(m) && !PvpFfa() && TeamOf(m) == team)
                mood.mates++;
        });
    }
    mood.stress = (hp < 40.0f ? 0.4f : 0.0f) + (known > mood.mates + 1 ? 0.3f : 0.0f) + (!g_meBombs.empty() ? 0.3f : 0.0f);
    ps.aggression = PsClamp(ps.aggression + 0.5f * mood.confidence - 0.5f * mood.tilt);
    ps.caution = PsClamp(ps.caution + 0.4f * mood.tilt - 0.3f * mood.confidence);
    ps.patience = PsClamp(ps.patience - 0.3f * mood.stress);
}

static bool PvpTryShootBreakable(void* bot, BotState& st, PvpBot& b, unsigned char* v, V3 eye, float* aim, float& fwd, float& side,
                                 unsigned short& buttons, float now)
{
    if (!st.navHit || now - st.navHitAt >= 2.0f || now < st.navHitAt)
        return false;
    void* brk = st.navHit;
    const char* cls = ClassName(brk);
    unsigned char* bv = cls && !strcmp(cls, "func_breakable") ? Vars(brk) : nullptr;
    V3 c = bv ? Center(brk) : V3{};
    if (!bv || !F<int>(bv, EV_SOLID) || F<float>(bv, EV_TAKEDAMAGE) <= 0.0f || F<float>(bv, EV_HEALTH) <= 0.0f || Len(c - eye) >= 200.0f)
        return false;

    static int reports = 0;
    if (b.lastBreakable != brk && reports++ < 30)
    {
        b.lastBreakable = brk;
        const char* model = String(F<int>(bv, 0xc8));
        Log("pvp control: '%s' shoots open the breakable in its way (%s, health %.0f)", AiName(bot).c_str(),
            model ? model : "?", F<float>(bv, EV_HEALTH));
    }
    aim[0] = PitchOf(c - eye);
    aim[1] = AngleDiff(YawOf(c - eye), 0.0f);
    PvpApplyView(v, aim);
    buttons &= ~IN_ATTACK;
    if (fmodf(now, 0.25f) < 0.12f)
        buttons |= IN_ATTACK;
    fwd = side = 0;
    buttons &= ~IN_JUMP;
    st.driven = true;
    st.pvpControl = true;
    return true;
}

// PvP-only difficulty curve (0=Easy, 2=Normal casual baseline, 4=Hard, 7=Elite).
static void PvpScaleSkill(Skill& skill, int tier)
{
    float aimLoose = 1.20f - 0.09f * tier; // Easy 1.20x, Normal 1.02x, Hard 0.84x, Elite 0.57x
    skill.turn *= 0.90f + 0.10f * tier;    // Easy 324 deg/s, Normal 594, Hard 936, Elite 1584
    skill.reaction *= 0.50f - 0.06f * tier; // Easy 0.25s, Normal 0.15s, Hard 0.08s, Elite 0.01s
    skill.error *= aimLoose;
    skill.flick *= aimLoose;
    skill.spread *= aimLoose;
    skill.settle *= 1.05f - 0.05f * tier;  // Easy 1.05x, Normal 0.95x, Hard 0.85x, Elite 0.70x
    skill.recoil = PsClamp(skill.recoil * (0.80f + 0.05f * tier)); // Easy 44%, Normal 60%, Hard 79%, Elite 100%
}

static void PvpAimAndFire(void* bot, BotState& st, PvpMood& mood, const PvpPlan& plan, const PvpSeen* memory, void* target,
                          bool planOn, unsigned char* v, float* aim, unsigned short& buttons, V3 eye, float moveYaw, int team,
                          float now, float dt, bool& firing, bool& pausing, const Skill& skill)
{
    float lookYaw = st.yaw, lookPitch = 0;
    void* fireAt = nullptr;
    if (target)
    {
        V3 d = AimPoint(target) - eye;
        lookYaw = YawOf(d);
        lookPitch = PitchOf(d);
        fireAt = target;
    }
    else if (planOn && plan.kind == PLAN_SEARCH)
        lookYaw = PvpSearchYaw(plan, now);
    else if (memory)
    {
        V3 d = memory->lastPos - eye;
        lookYaw = YawOf(d);
        lookPitch = PitchOf(d);
    }
    else if (planOn)
    {
        V3 d = plan.spot - eye;
        lookYaw = YawOf(d);
        lookPitch = PitchOf(d);
    }
    else
        lookYaw = moveYaw;

    if (now >= st.nextErr)
    {
        st.errYaw = ((rand() % 2001) / 1000.0f - 1.0f) * skill.error;
        st.errPitch = ((rand() % 2001) / 1000.0f - 1.0f) * skill.error * 0.6f;
        st.nextErr = now + 0.25f + (rand() % 30) / 100.0f;
    }
    if (fireAt != st.lastTarget)
    {
        st.lastTarget = fireAt;
        st.targetSince = now;
        float r = (rand() % 2001) / 1000.0f - 1.0f;
        st.flickYaw = (r >= 0 ? 0.5f + r * 0.5f : -0.5f + r * 0.5f) * skill.flick;
        st.flickPitch = ((rand() % 2001) / 1000.0f - 1.0f) * skill.flick * 0.4f;
    }
    float fade = expf(-dt / (skill.settle > 0.05f ? skill.settle : 0.05f));
    st.flickYaw *= fade;
    st.flickPitch *= fade;
    if (fireAt)
    {
        lookYaw += st.errYaw + st.flickYaw;
        lookPitch += st.errPitch + st.flickPitch;
    }
    float step = skill.turn * dt * (fireAt ? 1.45f : 1.0f);
    st.yaw = Approach(st.yaw, lookYaw, step);
    st.pitch = Approach(st.pitch, lookPitch, step);
    V3 punch = Vec((float*)(v + EV_PUNCHANGLE));
    aim[0] = st.pitch - punch.x * skill.recoil + st.shotPitch;
    aim[1] = AngleDiff(st.yaw - punch.y * skill.recoil + st.shotYaw, 0.0f);
    aim[0] = aim[0] < -89.0f ? -89.0f : aim[0] > 89.0f ? 89.0f : aim[0];

    bool reload = (buttons & IN_RELOAD) != 0;
    buttons &= ~(IN_ATTACK | IN_RELOAD);
    firing = false;
    pausing = false;
    if (fireAt && Len(AimPoint(fireAt) - eye) > 600.0f)
    {
        if (now >= st.burstPause && now >= st.burstEnd)
        {
            st.burstEnd = now + skill.burst * (0.7f + (rand() % 60) / 100.0f);
            st.burstPause = st.burstEnd + 0.25f + (rand() % 25) / 100.0f;
        }
        pausing = now >= st.burstEnd && now < st.burstPause;
    }
    if (fireAt && !pausing && now - st.targetSince >= skill.reaction)
    {
        float dist = Len(AimPoint(fireAt) - eye);
        float cone = HitCone(fireAt, dist);
        if (fabsf(AngleDiff(lookYaw, st.yaw)) < cone * 2.0f && fabsf(AngleDiff(lookPitch, st.pitch)) < cone * 2.0f)
        {
            TraceResult tr;
            Trace(eye, eye + Forward(st.pitch, st.yaw) * (dist + 64.0f), bot, 0, tr);
            bool clear = tr.pHit == fireAt || (tr.flFraction >= 0.99f) ||
                         (tr.pHit && (F<int>(Vars(tr.pHit), EV_FLAGS) & FL_CLIENT) && PvpIsEnemy(bot, tr.pHit, team));
            if (clear)
            {
                bool hold = HoldsTrigger(bot, st, now);
                if (hold || ++st.fireTick % 3 != 0)
                {
                    buttons |= IN_ATTACK;
                    firing = true;
                }
                st.lastOnTarget = now;
            }
        }
    }
    if (firing && fireAt)
    {
        mood.lastFireTarget = fireAt;
        mood.lastFiredAt = now;
    }
    if (firing && (!st.wasFiring || (st.fireTick % 4) == 0))
    {
        st.shotYaw = ((rand() % 2001) / 1000.0f - 1.0f) * skill.spread;
        st.shotPitch = ((rand() % 2001) / 1000.0f - 1.0f) * skill.spread * 0.7f;
    }
    else if (!firing)
    {
        st.shotYaw *= 0.8f;
        st.shotPitch *= 0.8f;
    }
    if (!firing && planOn && plan.kind == PLAN_PUSH && plan.prefireLeft > 0 && memory && now - memory->lastSeen < 1.2f &&
        Len(plan.spot - eye) < 700.0f && fabsf(AngleDiff(lookYaw, st.yaw)) < 4.0f)
    {
        TraceResult tr;
        if (Trace(eye, plan.spot, bot, 0, tr) || tr.flFraction > 0.95f)
        {
            if (plan.prefireLeft >= 0.35f)
            {
                g_pvpPrefires++;
                if (g_aiDebug)
                    AiLog("pvp: '%s' pre-fires where '%s' was", AiName(bot).c_str(), AiName(plan.enemy).c_str());
            }
            buttons |= IN_ATTACK;
            firing = true;
            const_cast<PvpPlan&>(plan).prefireLeft -= dt;
        }
    }
    st.wasFiring = firing;
    if (!firing && reload)
        buttons |= IN_RELOAD;
}

static void PvpApplyNadeReactions(void* bot, BotState& st, PvpMood& mood, const Personality& ps, const PvpSeen* memory, V3 eye,
                                  V3 me, float* aim, unsigned short& buttons, bool& firing, bool& ownMove, float& myYaw,
                                  int tier, float now, float dt, const Skill& skill)
{
    for (auto& kv : g_pvpNades)
    {
        const PvpNade& n = kv.second;
        float d = Len(n.at - eye);
        void* owner = *(void**)(Vars(kv.first) + ME_EV_OWNER);
        if (n.kind == 1 && d < 350.0f && owner != bot && now >= mood.evadeUntil && !mood.nadesDone.count(kv.first))
        {
            mood.nadesDone.insert(kv.first);
            mood.evadeUntil = now + 1.2f;
            mood.evadeYaw = YawOf(me - n.at);
            g_pvpEvades++;
            if (g_aiDebug)
                AiLog("pvp: '%s' runs from an HE (%.0f u)", AiName(bot).c_str(), d);
        }
        else if (n.kind == 2 && d < 900.0f && now >= mood.flashUntil && fabsf(AngleDiff(YawOf(n.at - eye), st.yaw)) < 60.0f &&
                 !mood.nadesDone.count(kv.first))
        {
            TraceResult tr;
            float& seenAt = mood.flashSeenAt[kv.first];
            bool sees = Trace(eye, n.at, bot, 1, tr) || tr.flFraction > 0.95f;
            if (!sees)
                seenAt = 0;
            else if (seenAt == 0)
                seenAt = now;
            float notice = (0.3f + 0.4f * (1.0f - ps.reaction)) * (1.3f - 0.08f * tier);
            if (sees && seenAt > 0 && now - seenAt >= notice)
            {
                mood.nadesDone.insert(kv.first);
                mood.flashUntil = now + 1.0f;
                mood.flashYaw = YawOf(eye - n.at);
                g_pvpTurnAways++;
                if (g_aiDebug)
                    AiLog("pvp: '%s' turns from a flashbang (%.0f u)", AiName(bot).c_str(), d);
            }
        }
    }
    if (now < mood.blindUntil)
    {
        bool spray = ps.aggression > 0.6f && memory && fmodf(now, 0.3f) < 0.15f;
        buttons &= ~IN_ATTACK;
        if (spray)
            buttons |= IN_ATTACK;
    }
    if (now < mood.flashUntil)
    {
        st.yaw = Approach(st.yaw, mood.flashYaw, skill.turn * dt * 2.0f);
        aim[1] = AngleDiff(st.yaw, 0.0f);
        buttons &= ~IN_ATTACK;
        firing = false;
    }
    if (now < mood.evadeUntil)
    {
        ownMove = true;
        myYaw = WalkYaw(bot, me, mood.evadeYaw, 40.0f);
        buttons &= ~IN_ATTACK;
    }
}

static void PvpApplyCoverAndFootwork(void* bot, BotState& st, PvpBot& b, const Personality& ps, const PvpSeen* memory, void* target,
                                     bool planOn, bool reload, bool firing, bool pausing, bool evading, unsigned char* v,
                                     const float* aim, float& fwd, float& side, unsigned short& buttons, float speed, float moveYaw,
                                     bool& ownMove, float& myYaw, V3 me, int team, int tier, float now, const Skill& skill)
{
    PvpMood& mood = b.mood;
    bool still = false, duck = false, walkQuiet = false;
    mood.holdingAngle = false;
    if (target)
    {
        int clip = PvpClip(bot);
        bool needReload = clip == 0 || reload;
        bool hurtBad = F<float>(v, EV_HEALTH) < 35.0f && ps.aggression < 0.6f;
        if ((needReload || hurtBad) && now >= mood.coverUntil)
        {
            mood.hasCover = PvpCoverPoint(bot, me, Eye(target), mood.coverPt);
            mood.coverUntil = now + 2.5f;
            mood.reloading = needReload;
            mood.inCover = false;
            if (needReload)
                g_pvpReloads++;
            else
                g_pvpHurtCovers++;
            if (g_aiDebug)
                AiLog("pvp: '%s' %s: %s", AiName(bot).c_str(), needReload ? "reloads" : "is hurt",
                      mood.hasCover ? "to cover" : "no cover near, in the open");
        }
    }
    if (!evading && now < mood.coverUntil && mood.hasCover && (target || memory))
    {
        ownMove = true;
        bool there = Len2D(me - mood.coverPt) < 40.0f;
        if (there && !mood.inCover)
        {
            mood.inCover = true;
            if (mood.reloading)
                g_pvpReloadsCovered++;
        }
        V3 wp;
        int nav = there ? 0 : PvpNextWaypoint(bot, st, me, mood.coverPt, 40.0f, wp);
        if (nav == 1)
            myYaw = WalkYaw(bot, me, YawOf(wp - me), 40.0f);
        else if (nav == 0)
            still = true;
        else
        {
            mood.hasCover = false;
            ownMove = false;
        }
        if (mood.reloading)
        {
            buttons &= ~IN_ATTACK;
            buttons |= IN_RELOAD;
        }
    }
    else if (target && !evading)
    {
        ownMove = true;
        float tDist = Len(AimPoint(target) - Eye(bot));
        if (ps.archetype == PS_RUSHER && tier >= 1 && tDist < 750.0f &&
            now - st.targetSince < 0.12f && now > mood.swingUntil + 1.5f)
        {
            mood.swingUntil = now + 0.30f;
            mood.swingSide = (rand() % 2) ? 1.0f : -1.0f;
        }
        bool wideSwing = (ps.archetype == PS_RUSHER && now < mood.swingUntil);
        bool shooting = firing || (!pausing && now - st.targetSince >= skill.reaction && now - st.lastOnTarget < 0.4f);
        bool closeStrafe = tier >= 1 && ps.archetype != PS_ANCHOR &&
                           ((tDist < 260.0f && ps.aggression >= 0.45f) ||
                            (tDist < 650.0f && fmodf(now + (float)(st.slot % 5) * 0.23f, 1.0f) < 0.38f));
        if (wideSwing)
        {
            myYaw = ClearYaw(bot, me, st.yaw + 90.0f * mood.swingSide, 64.0f);
            mood.strafing = true;
            duck = false;
        }
        else if (shooting && !closeStrafe)
        {
            V3 vel = Vec((float*)(v + EV_VELOCITY));
            float vspd = Len2D(vel);
            if (tier >= 2 && vspd > 110.0f && now >= mood.counterUntil && now - mood.brakedAt > 0.25f)
            {
                mood.counterUntil = now + 0.08f;
                mood.counterYaw = YawOf(vel) + 180.0f;
                mood.brakedAt = now;
            }
            mood.strafing = false;
            if (now < mood.counterUntil)
                myYaw = mood.counterYaw;
            else
                still = true;
            if (ps.archetype == PS_RUSHER)
                duck = false;
            else if (ps.archetype == PS_ANCHOR)
            {
                duck = (Len(AimPoint(target) - Eye(bot)) > 350.0f || mood.supp > 0.35f);
                mood.holdingAngle = true;
            }
            else
                duck = (Len(AimPoint(target) - Eye(bot)) > 800.0f && ps.caution > 0.55f) ||
                       (mood.supp > 0.6f && ps.caution > 0.55f);
        }
        else if (mood.supp > 0.6f && ps.caution > 0.55f)
            myYaw = ClearYaw(bot, me, YawOf(me - Origin(target)), 64.0f);
        else if (tier < 1)
            still = true;
        else
        {
            if (now >= st.nextStrafe)
            {
                st.strafeSide = -st.strafeSide;
                st.nextStrafe = now + 0.4f + (rand() % 50) / 100.0f;
            }
            myYaw = ClearYaw(bot, me, st.yaw + 90.0f * st.strafeSide, 64.0f);
            mood.strafing = true;
        }
    }
    else if (planOn && !evading)
    {
        g_pvpCarefulTeam = (ps.caution >= 0.55f && (team == 1 || team == 2)) ? team : 0;
        g_pvpDeathAvoidCounted = false;
        ownMove = PvpPlanMove(bot, st, b, ps, team, me, now, myYaw, still, duck, walkQuiet);
        g_pvpCarefulTeam = 0;
    }

    if (ownMove)
    {
        float spd = still ? 0.0f : walkQuiet ? 130.0f : 250.0f;
        float rel = (myYaw - aim[1]) / RAD;
        fwd = cosf(rel) * spd;
        side = -sinf(rel) * spd;
        if (duck)
            buttons |= IN_DUCK;
        if (still)
            buttons &= ~IN_JUMP;
    }
    else if (speed > 1.0f)
    {
        float rel = (moveYaw - aim[1]) / RAD;
        fwd = cosf(rel) * speed;
        side = -sinf(rel) * speed;
    }
}

static bool PvpMixedCore(void* bot, BotState& st, unsigned char* v, float* aim, float& fwd, float& side, unsigned short& buttons,
                         unsigned char msec)
{
    float now = Now();
    bool was = st.pvpControl;
    st.pvpControl = false;
    if (g_pvpLevel != g_nav.level)
    {
        g_pvpLevel = g_nav.level;
        PvpResetAll();
    }
    PvpReport(now);

    float dt = msec ? msec / 1000.0f : 0.016f;
    Personality ps = PersonalityOf(bot);
    int team = TeamOf(bot);
    V3 eye = Eye(bot);
    int tier = PvpTier(bot, &st);
    PvpBot& b = PvpOf(bot);

    // Perception and mood always run, even while holding knife/grenade/C4 or interacting with an objective.
    void* target = nullptr;
    bool unnoticed = false;
    void* noticing = nullptr;
    PvpUpdatePerception(bot, b, ps, team, st.slot, eye, F<float>(v, EV_VANGLE + 4), now, dt, tier, target, unnoticed, noticing);

    const PvpSeen* memory = nullptr;
    void* memEnemy = nullptr;
    int known = 0;
    for (auto& kv : b.seen)
    {
        if (!kv.second.spotted || !Alive(kv.first))
            continue;
        known++;
        if (!target && now - kv.second.lastSeen > 0.05f && (!memory || kv.second.lastSeen > memory->lastSeen))
        {
            memory = &kv.second;
            memEnemy = kv.first;
        }
    }

    PvpUpdateMoodAndSupply(bot, st, b, v, ps, team, eye, known, tier, now, dt);

    if ((buttons & PVP_IN_USE) || !PvpGunInHand(bot))
    {
        b.view.at = now;
        b.view.state = 0;
        b.view.about = nullptr;
        b.view.plan = 0;
        if (was)
            st.aimInit = false;
        return false;
    }

    PvpPlan& plan = b.plan;
    if (target && plan.kind)
        PvpPlanEnd(bot, plan, "the enemy showed");
    else if (!target && memEnemy && now - memory->lastSeen < 1.5f && (plan.kind == PLAN_NONE || plan.enemy != memEnemy))
        PvpPlanStart(bot, plan, memEnemy, *memory, ps, b.mood, team, eye, known, now, tier);
    if (plan.kind && (now > plan.until || !Alive(plan.enemy)))
    {
        bool timeUp = now > plan.until && Alive(plan.enemy);
        if (!(timeUp && PvpSearchStart(bot, b, ps, Origin(bot), st.yaw, now, tier, "its time up")))
            PvpPlanEnd(bot, plan, timeUp ? "its time" : "the enemy is dead");
    }
    if (!target && !(plan.kind && plan.defuse))
    {
        void* defuseE = nullptr;
        PvpSeen* defuseS = nullptr;
        for (auto& kv : b.seen)
            if (now - kv.second.heardAt < 1.0f && Alive(kv.first) && kv.second.heardWhat &&
                !strcmp(kv.second.heardWhat, "defuse") && (!defuseS || kv.second.heardAt > defuseS->heardAt))
                defuseE = kv.first, defuseS = &kv.second;
        if (defuseS)
            PvpHearStart(bot, b, defuseE, *defuseS, ps, team, eye, now);
    }
    if (!target && plan.kind == PLAN_NONE && !(memory && now - memory->lastSeen < 1.5f))
    {
        void* heardE = nullptr;
        PvpSeen* heardS = nullptr;
        for (auto& kv : b.seen)
            if (!kv.second.spotted && now - kv.second.heardAt < 1.0f && Alive(kv.first) &&
                (!heardS || kv.second.heardAt > heardS->heardAt))
                heardE = kv.first, heardS = &kv.second;
        if (heardS && now >= b.mood.nextHearPlan)
        {
            PvpHearStart(bot, b, heardE, *heardS, ps, team, eye, now);
            b.mood.nextHearPlan = now + 6.0f + 6.0f * ps.patience;
        }
    }

    bool planOn = plan.kind != PLAN_NONE;
    if (planOn && !target)
        PvpNadeDecide(bot, b, ps, team, eye, now, tier);
    else if (!target)
    {
        double dt0 = PerfNow();
        PvpDeathSpotFlash(bot, b, ps, team, eye, now, tier);
        double dt1 = PerfNow() - dt0;
        g_pvpT[5] += dt1;
        g_pvpT[3] -= dt1;
    }

    if (!target && PvpTryShootBreakable(bot, st, b, v, eye, aim, fwd, side, buttons, now))
        return true;

    PvpView& view = b.view;
    view.at = now;
    if (!target && !unnoticed && !memory && !planOn)
    {
        if (buttons & IN_ATTACK)
            g_pvpHeldStock++;
        buttons &= ~IN_ATTACK;
        if (was)
            st.aimInit = false;
        view.state = 0;
        view.about = nullptr;
        int role = 0;
        bool holdAim = false, holdDuck = false, walkQuiet = false;
        float holdYaw = 0.0f;
        bool manualOrder = st.ordered && st.order != ORDER_INDEPENDENT;
        g_pvpCarefulTeam = (ps.caution >= 0.55f && (team == 1 || team == 2)) ? team : 0;
        g_pvpDeathAvoidCounted = false;
        bool usedRole = !manualOrder && PvpRoundRole(bot, st, b, ps, team, Origin(bot), now, aim[1], fwd, side, role, holdAim,
                                                     holdYaw, holdDuck, walkQuiet);
        g_pvpCarefulTeam = 0;
        if (usedRole)
            b.mood.roamUntil = 0, b.mood.idleSince = -100;
        else if (!manualOrder && PvpRespawnMode() &&
                 PvpRespawnUnstick(bot, st, b.mood, v, team, Origin(bot), now, fwd, side, aim[1]))
            usedRole = true;
        if (!usedRole && !st.path.empty())
            st.path.clear();
        if (usedRole && fabsf(fwd) < 1.0f && fabsf(side) < 1.0f)
            buttons &= ~IN_JUMP;
        view.plan = role;
        float speed = sqrtf(fwd * fwd + side * side);
        if (walkQuiet && speed > 130.0f)
        {
            float sc = 130.0f / speed;
            fwd *= sc;
            side *= sc;
            speed = 130.0f;
        }
        float mvYaw = speed > 1.0f ? aim[1] + atan2f(-side, fwd) * RAD : aim[1];
        float gy = 0, gp = 0;
        bool slowDown = false;
        double dt0 = PerfNow();
        bool deathPreAim = PvpDeathSpotPreAim(bot, b.mood, ps, team, eye, mvYaw, F<float>(v, EV_VANGLE + 4), now, tier,
                                                dt, gy, gp, slowDown);
        {
            double dt1 = PerfNow() - dt0;
            g_pvpT[5] += dt1;
            g_pvpT[3] -= dt1;
        }
        if (slowDown && speed > 1.0f)
        {
            fwd *= 0.6f;
            side *= 0.6f;
            speed *= 0.6f;
        }
        bool glance = false;
        if (!deathPreAim)
        {
            double ct = PerfNow();
            glance = PvpCorner(bot, b.mood, ps, team, eye, mvYaw, speed > 60.0f, F<float>(v, EV_VANGLE + 4), now, tier,
                               dt, gy, gp);
            double t = PerfNow() - ct;
            g_pvpT[4] += t;
            g_pvpT[3] -= t;
        }
        if (deathPreAim || glance)
        {
            aim[0] = gp;
            aim[1] = AngleDiff(gy, 0.0f);
            if (speed > 1.0f)
            {
                float rel = (mvYaw - aim[1]) / RAD;
                fwd = cosf(rel) * speed;
                side = -sinf(rel) * speed;
            }
            PvpApplyView(v, aim);
            st.driven = true;
            view.plan = deathPreAim ? PLAN_DEATH_SPOT : PLAN_CORNER;
        }
        else if (holdAim)
        {
            float d = AngleDiff(holdYaw, aim[1]);
            float rate = 180.0f * dt;
            aim[1] = AngleDiff(aim[1] + (d > rate ? rate : d < -rate ? -rate : d), 0.0f);
            aim[0] = 0.0f;
            PvpApplyView(v, aim);
            st.driven = true;
        }
        if (holdDuck)
            buttons |= IN_DUCK;
        return false;
    }

    b.mood.roamUntil = 0;
    b.mood.idleSince = -100;
    if (!st.aimInit || !was)
    {
        st.yaw = F<float>(v, EV_VANGLE + 4);
        st.pitch = F<float>(v, EV_VANGLE);
        st.aimInit = true;
        g_pvpTakeovers++;
    }
    float stockYaw = aim[1];
    float speed = sqrtf(fwd * fwd + side * side);
    float moveYaw = speed > 1.0f ? stockYaw + atan2f(-side, fwd) * RAD : st.yaw;
    MatchBot* rb = RoomBotOf(bot, st);
    Skill skill = CurrentSkill(rb ? rb->skill : -1);
    PsAim(bot, skill);
    PvpScaleSkill(skill, tier);
    skill.error *= (1.0f + 1.2f * b.mood.supp) * (1.0f + 0.5f * b.mood.stress);
    skill.flick *= 1.0f + 1.2f * b.mood.supp;
    skill.spread *= 1.0f + 1.0f * b.mood.supp;
    skill.reaction *= 1.0f - 0.2f * b.mood.stress;

    bool reload = (buttons & IN_RELOAD) != 0;
    bool firing = false, pausing = false;
    PvpAimAndFire(bot, st, b.mood, plan, memory, target, planOn, v, aim, buttons, eye, moveYaw, team, now, dt, firing, pausing, skill);

    bool ownMove = false;
    float myYaw = moveYaw;
    V3 me = Origin(bot);
    PvpApplyNadeReactions(bot, st, b.mood, ps, memory, eye, me, aim, buttons, firing, ownMove, myYaw, tier, now, dt, skill);
    bool evading = now < b.mood.evadeUntil;

    PvpApplyCoverAndFootwork(bot, st, b, ps, memory, target, planOn, reload, firing, pausing, evading, v, aim, fwd, side, buttons,
                             speed, moveYaw, ownMove, myYaw, me, team, tier, now, skill);
    PvpApplyView(v, aim);
    st.driven = true;
    st.pvpControl = true;
    if (target)
    {
        view.state = now - st.targetSince >= skill.reaction ? 3 : 2;
        view.about = target;
    }
    else if (memory || planOn)
    {
        view.state = 4;
        view.about = memory ? memEnemy : plan.enemy;
        view.until = planOn ? plan.until : memory->lastSeen + (2.5f + 4.0f * ps.patience) * PvpMemoryScale(tier);
    }
    else
    {
        view.state = 1;
        view.about = noticing;
    }
    view.plan = planOn ? plan.kind : 0;
    return true;
}

static void BeamW(V3 a, V3 b, int r, int g, int bl, int life, int width)
{
    short sprite = *(short*)(MP_BEAM_SPRITE + g_mpDelta);
    if (sprite <= 0 || !g_MessageBegin)
        return;
    g_MessageBegin(0 /* MSG_BROADCAST */, 23 /* SVC_TEMPENTITY */, nullptr, nullptr);
    g_WriteByte(0); // TE_BEAMPOINTS
    g_WriteCoord(a.x);
    g_WriteCoord(a.y);
    g_WriteCoord(a.z);
    g_WriteCoord(b.x);
    g_WriteCoord(b.y);
    g_WriteCoord(b.z);
    g_WriteShort(sprite);
    g_WriteByte(0);
    g_WriteByte(10);
    g_WriteByte(life);
    g_WriteByte(width);
    g_WriteByte(0);
    g_WriteByte(r);
    g_WriteByte(g);
    g_WriteByte(bl);
    g_WriteByte(200);
    g_WriteByte(0);
    g_MessageEnd();
}

static void PvpDraw(void* bot, const PvpBot& b, void* you)
{
    if (!g_aiShow || !you || Len(Origin(bot) - Origin(you)) > 3000.0f)
        return;
    V3 eye = Eye(bot) + V3{ 0, 0, -4 };
    float now = Now();
    for (auto& kv : b.seen)
    {
        const PvpSeen& s = kv.second;
        if (!s.spotted && s.aware > 0.02f && now - s.lastSeen < 0.3f)
            BeamW(eye, eye + (s.lastPos - eye) * s.aware, 255, 220, 40, 2, 6);
    }
    if ((b.view.state == 2 || b.view.state == 3) && b.view.about)
        BeamW(eye, AimPoint(b.view.about), 255, b.view.state == 3 ? 30 : 130, 30, 2, b.view.state == 3 ? 12 : 8);
    else if (b.view.state == 4 && b.view.about)
    {
        auto it = b.seen.find(b.view.about);
        if (it != b.seen.end())
        {
            V3 p = it->second.lastPos;
            BeamW(eye, p, 60, 120, 255, 2, 6);
            BeamW(p - V3{ 0, 0, 40 }, p + V3{ 0, 0, 40 }, 60, 120, 255, 2, 16);
        }
    }
}

static void PvpLook(void* you)
{
    static float next = 0;
    float now = Now();
    if (!g_aiLook || !you || (now < next && now > next - 2.0f))
        return;
    next = now + 0.25f;
    V3 eye = Eye(you);
    V3 fwd = Forward(F<float>(Vars(you), EV_VANGLE), F<float>(Vars(you), EV_VANGLE + 4));
    void* best = nullptr;
    float bestAng = 10.0f;
    for (auto& kv : g_pvpBots)
    {
        void* b = kv.first;
        if (!Alive(b) || now - kv.second.view.at > 1.0f)
            continue;
        V3 d = Center(b) - eye;
        float len = Len(d);
        if (len < 1.0f)
            continue;
        float cosA = (d.x * fwd.x + d.y * fwd.y + d.z * fwd.z) / len;
        float ang = acosf(cosA > 1.0f ? 1.0f : cosA < -1.0f ? -1.0f : cosA) * RAD;
        if (ang < bestAng)
        {
            bestAng = ang;
            best = b;
        }
    }
    if (!best)
        return;
    const PvpBot& pb = g_pvpBots[best];
    const PvpView& v = pb.view;
    const Personality& ps = PersonalityOf(best);
    static const char* const states[] = { "moving (the game's AI)", "sees someone, hasn't noticed", "aiming (reaction)", "ready to fire",
                                          "remembering" };
    char what[96];
    if (v.state >= 1 && v.state <= 4 && v.about)
        snprintf(what, sizeof(what), "%s: %s", states[v.state], v.about == you ? "YOU" : AiName(v.about).c_str());
    else
        snprintf(what, sizeof(what), "%s", states[v.state < 0 || v.state > 4 ? 0 : v.state]);
    float aware = 0, spot = 0;
    auto me = pb.seen.find(you);
    if (me != pb.seen.end())
    {
        aware = me->second.spotted ? 1.0f : me->second.aware;
        spot = me->second.spotTime;
    }
    MatchBot* rb = nullptr;
    if (BotState* st = FindBotState(best))
        rb = RoomBotOf(best, *st);
    Skill sk = CurrentSkill(rb ? rb->skill : -1);
    PsAim(best, sk);
    PvpScaleSkill(sk, PvpTier(best));
    char text[400];
    static const char* const tiers[] = { "Easy", "Fair", "Normal", "Tough", "Hard", "Very Hard", "Expert", "Elite" };
    char needs[24] = "-";
    if (spot > 0.0f)
        snprintf(needs, sizeof(needs), "%.2f s", spot);
    int n = snprintf(text, sizeof(text), "%s [%s] %s  |  %s  |  noticed you %.0f%% (needs %s), reaction %.2f s", AiName(best).c_str(),
                     PsKind(ps).c_str(), tiers[PvpTier(best)], what, aware * 100.0f, needs, sk.reaction);
    if (v.state == 4 && n > 0 && n < (int)sizeof(text))
        snprintf(text + n, sizeof(text) - n, "  |  %s%s, %.1f s left", v.plan ? "its plan: " : "memory", v.plan ? g_pvpPlanNames[v.plan] : "",
                 v.until - now > 0 ? v.until - now : 0.0f);
    ShPrintAs(you, 4 /* HUD_PRINTCENTER */, text);
}

static bool PvpMixed(void* bot, BotState& st, unsigned char* v, float* aim, float& fwd, float& side, unsigned short& buttons,
                     unsigned char msec)
{
    float now = Now();
    if (g_pvpLevel != g_nav.level)
    {
        g_pvpLevel = g_nav.level;
        PvpResetAll();
    }
    double t0 = PerfNow();
    PvpTradeWatch(now);
    double t1 = PerfNow();
    PvpNadeWatch(now);
    double t2 = PerfNow();
    if (PvpThrowStep(bot, st, v, aim, fwd, side, buttons, now))
        return true;
    bool ours = PvpMixedCore(bot, st, v, aim, fwd, side, buttons, msec);
    g_pvpT[0] += t1 - t0;
    g_pvpT[1] += t2 - t1;
    g_pvpT[3] += PerfNow() - t2;
    if (g_aiShow || g_aiLook)
    {
        void* you = YourEdict();
        PvpBot& pb = PvpOf(bot);
        if (g_aiShow && (now >= pb.nextDraw || now < pb.nextDraw - 1.0f))
        {
            pb.nextDraw = now + 0.2f;
            PvpDraw(bot, pb, you);
        }
        PvpLook(you);
    }
    return ours;
}

static void CmdAiShow()
{
    const char* a = g_CmdArgv(1);
    g_aiShow = a && *a ? atoi(a) : !g_aiShow;
    Con("ai_show %d: %s\n", g_aiShow, g_aiShow ? "bots' perception as beams (yellow noticing, orange aiming, red firing, blue memory)"
                                               : "off");
}

static void CmdAiLook()
{
    const char* a = g_CmdArgv(1);
    g_aiLook = a && *a ? atoi(a) : !g_aiLook;
    Con("ai_look %d: %s\n", g_aiLook, g_aiLook ? "the bot nearest your crosshair, in the middle of the screen" : "off");
}
