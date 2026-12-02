// Shared state, unified per-bot container, map/disconnect lifecycle, and player queries for PvP modes (0..7).

static const int PVP_IN_USE = 32;
static const int PVP_EV_BUTTON = 0x1a4;

enum PvpPlanKind
{
    PLAN_NONE,
    PLAN_HOLD,
    PLAN_WAIT,
    PLAN_FOLLOW,
    PLAN_PUSH,
    PLAN_FLANK,
    PLAN_INVESTIGATE, // heard: walks to the sound pre-aimed
    PLAN_LISTEN,      // heard: turns to it and holds (escalates to investigating unless careful or hurt)
    PLAN_SEARCH,      // the spot reached with nobody, or the memory run out: checks the angles round it a moment
    PLAN_ANCHOR,      // phase 6, bomb defusal, no enemy known yet: a careful CT holding its site
    PLAN_INFO,        // an aggressive CT out towards the T side for information, then to its site
    PLAN_TO_SITE,     // the other CTs walking to the site they were given
    PLAN_LET_LEAD,    // a careful T letting a bolder one take the entry
    PLAN_CORNER,      // phase 7: on the move, nobody known, a glance at a hiding spot (a corner) it hasn't cleared
    PLAN_DEATH_SPOT,  // phase 8: near a recent team death spot, slowing down and pre-aiming the killer's spot
    PLAN_RETAKE_WAIT, // phase 9: CT staging outside site to group before retaking
    PLAN_RETAKE,      // phase 9: CT pushing planted bomb site together
    PLAN_POST_PLANT,  // phase 9: T holding angles near the planted bomb
    PLAN_LURK,        // Lurker quiet flank/off-angle split
    PLAN_BUDDY,       // Support tethering to a bolder teammate
    PLAN_KINDS
};
static const char* const g_pvpPlanNames[] = { "", "hold", "wait", "follow", "push", "flank", "investigate", "listen", "search",
                                              "anchor", "info", "to site", "let lead", "check corner", "death spot",
                                              "retake wait", "retake", "post plant", "lurk", "buddy" };

struct PvpSeen
{
    float aware = 0;      // 0..1: 1 = spotted
    float lastSeen = -100;
    float since = -1;     // when it first came into view this time
    V3 lastPos{};
    bool spotted = false;
    float spotTime = 0;   // how long noticing it takes now (the last look)
    float heardAt = -100;
    V3 heardPos{};
    const char* heardWhat = "";
    bool heardFromMate = false;
    float calledAt = -100;
    float lookedAt = -100;
};

struct PvpView
{
    int state = 0;        // 0 moving/stock, 1 an enemy in view not noticed yet, 2 aiming (reaction), 3 ready to fire, 4 remembering
    void* about = nullptr;
    float until = 0;
    float at = -100;
    int plan = 0;
};

struct PvpPlan
{
    int kind = PLAN_NONE;
    void* enemy = nullptr;
    void* follow = nullptr;
    V3 spot{}, via{};
    bool viaDone = true;
    float since = 0, until = 0, prefireLeft = 0;
    float escalateAt = 0;
    float peekUntil = 0, nextPeek = 0, peekSide = 1;
    float searchYaw = 0;
    int searches = 0;
    bool nadeDone = false;
    bool defuse = false;
};

struct PvpMood
{
    float hp = -1, hitAt = -100;
    bool strafing = false;
    float counterUntil = 0, counterYaw = 0;
    float supp = 0;
    bool suppressed = false;
    float coverUntil = 0;
    V3 coverPt{};
    bool hasCover = false, inCover = false, reloading = false;
    float confidence = 0, tilt = 0, stress = 0;
    void* lastFireTarget = nullptr;
    float lastFiredAt = -100, lastCmd = -100, tradeUntil = 0, matesAt = -100;
    int mates = 0;
    float evadeUntil = 0, evadeYaw = 0, flashUntil = 0, flashYaw = 0;
    float blindUntil = 0, nextHearPlan = 0, nextSearch = 0;
    int nadeKind = 0, nadeStage = 0;
    float nadeStageAt = 0, nadePitch = 0, nadeYaw = 0, nextThrow = 0, suppliedRound = -100;
    bool supplyBought = false;
    unsigned char nadeMask = 0;
    float nadeMaskAt = -100;
    int cornerSpot = -1;
    float cornerUntil = 0, cornerFrom = 0, nextCorner = 0, cornerRound = -100, cornerYaw = 0;
    std::vector<unsigned char> cleared;
    int deathSpotId = -1;
    float deathSpotUntil = 0, deathSpotFrom = 0, deathSpotYaw = 0, deathSpotRound = -100;
    float nextDeathScan = 0, nextDeathFlash = 0, nextNadeDecide = 0;
    std::vector<int> deathCleared;
    float lastScanAt = -100;
    void* scanTarget = nullptr;
    void* scanNoticing = nullptr;
    bool scanUnnoticed = false;
    std::set<void*> nadesDone;
    std::map<void*, float> flashSeenAt;
    V3 lastPos{};
    float roundStart = -100;
    int site = -1, role = 0;
    bool roleLogged = false;
    float retakeWaitUntil = 0, retakeWaitAt = -100;
    bool postPlantLogged = false;
    V3 postPlantSpot{};
    bool hasPostPlantSpot = false;
    float postPlantSpotAt = -100;
    float brakedAt = -100;
    float swingUntil = 0, swingSide = 1.0f;
    float anchorYaw = 0, anchorYawAt = -100;
    bool holdingAngle = false;
    void* buddy = nullptr;
    float buddyAt = -100;
    unsigned char supplyWant = 0;
    float navFailUntil = 0;
    V3 navFailGoal{};
    float idleSince = -100;
    V3 idlePos{};
    V3 roamGoal{};
    float roamUntil = 0;
};

struct PvpBot
{
    PvpView view;
    PvpPlan plan;
    PvpMood mood;
    std::unordered_map<void*, PvpSeen> seen;
    bool alive = false;
    bool aliveSet = false;
    float siteRound = -100;
    int site = -1;
    float nextDraw = -100;
    void* lastBreakable = nullptr;
};

struct PvpNade
{
    int kind;
    V3 at;
    float since;
};

struct PvpDeathSpot
{
    V3 victimPos{};
    V3 killerPos{};
    int area = -1;
    int roundIdx = 0;
    int id = 0;
    float at = 0;
};

static std::unordered_map<void*, PvpBot> g_pvpBots;
static std::map<void*, PvpNade> g_pvpNades;
static std::vector<PvpDeathSpot> g_pvpDeathSpots[4];
static std::vector<float> g_pvpDeathAreaCost[4];
static int g_pvpRoundIdx = 0;
static float g_pvpRoundTime = -100;
static int g_pvpNextDeathSpotId = 0;
static int g_pvpCarefulTeam = 0;
static bool g_pvpDeathAvoidCounted = false;
struct PvpPlayerSnap
{
    void* edict;
    V3 origin, eye, aimPt, vel, fwd;
    float health;
    int team, flags;
    bool alive, isBot, firing;
};
static std::vector<void*> g_pvpPlayers;
static std::vector<PvpPlayerSnap> g_pvpSnap;
static float g_pvpPlayersAt = -1;
static float g_pvpNadesAt = -100;
static float g_pvpTradeAt = -100;
static float g_pvpTeamNadeAt[4] = { -100, -100, -100, -100 };
static int g_pvpLevel = -1;
static int g_aiShow = 0, g_aiLook = 0;

// Minute report counters
static int g_pvpSpots = 0, g_pvpTakeovers = 0, g_pvpLightMin = 999, g_pvpLightMax = -1, g_pvpDark = 0;
static float g_pvpSpotSum = 0, g_pvpNextReport = 0;
static int g_pvpPlans[PLAN_KINDS] = {}, g_pvpPrefires = 0, g_pvpEscalations = 0, g_pvpHeldStock = 0;
static int g_pvpHeardSteps = 0, g_pvpHeardShots = 0, g_pvpCallouts = 0;
static int g_pvpSuppressions = 0, g_pvpFlinches = 0, g_pvpReloads = 0, g_pvpReloadsCovered = 0, g_pvpHurtCovers = 0;
static int g_pvpSpotCallouts = 0, g_pvpTrades = 0, g_pvpKills = 0, g_pvpDeaths = 0;
static int g_pvpThrowsHe = 0, g_pvpThrowsFlash = 0, g_pvpThrowsSmoke = 0, g_pvpThrowsByBots = 0, g_pvpEvades = 0, g_pvpTurnAways = 0;
static int g_pvpRoles[PLAN_KINDS] = {};
static int g_pvpBlinded = 0;
static int g_pvpNadeTries = 0, g_pvpNadeThrown = 0, g_pvpNadeAborts = 0, g_pvpNadeNoArc = 0, g_pvpNadeBought = 0;
static double g_pvpT[6] = {};
static const char* const g_pvpTNames[] = { "trade watch", "grenade watch", "look", "rest", "corners", "death spots" };
static int g_cornerGlances = 0, g_cornerBlocked = 0, g_cornerPassed = 0, g_cornerTeamSkips = 0;
static int g_pvpDeathPreAims = 0, g_pvpDeathFlashes = 0, g_pvpDeathAvoids = 0;
static bool g_pvpTeamSave[4] = {};
static int g_pvpTeamEcoRound[4] = { -1, -1, -1, -1 };
static float g_pvpBombPlantedAt = -100;
static int g_pvpEcoSaves = 0, g_pvpRetakeWaits = 0, g_pvpPostPlants = 0;

static PvpBot& PvpOf(void* bot)
{
    return g_pvpBots[bot];
}

static void PvpRebuildDeathAreaCost(int team)
{
    if (team != 1 && team != 2)
        return;
    auto& spots = g_pvpDeathSpots[team];
    spots.erase(std::remove_if(spots.begin(), spots.end(),
                               [](const PvpDeathSpot& s) { return g_pvpRoundIdx - s.roundIdx >= 3; }),
                spots.end());
    auto& costs = g_pvpDeathAreaCost[team];
    costs.assign(g_nav.areas.size(), 0.0f);
    for (const PvpDeathSpot& s : spots)
        if (s.area >= 0 && s.area < (int)costs.size())
            costs[s.area] = 450.0f;
}

static bool PvpDeathClearedHas(const std::vector<int>& cleared, int id)
{
    return std::find(cleared.begin(), cleared.end(), id) != cleared.end();
}

static void PvpMaybeAdvanceRound(float now)
{
    if (g_pvpRoundTime < 0 || now - g_pvpRoundTime > 15.0f || now < g_pvpRoundTime)
    {
        g_pvpRoundTime = now;
        g_pvpRoundIdx++;
        PvpRebuildDeathAreaCost(1);
        PvpRebuildDeathAreaCost(2);
    }
}

static void PvpResetAll()
{
    g_pvpBots.clear();
    g_pvpNades.clear();
    for (auto& ds : g_pvpDeathSpots)
        ds.clear();
    for (auto& dc : g_pvpDeathAreaCost)
        dc.clear();
    g_pvpRoundIdx = 0;
    g_pvpRoundTime = -100;
    g_pvpNextDeathSpotId = 0;
    g_pvpCarefulTeam = 0;
    g_pvpDeathAvoidCounted = false;
    g_pvpDeathPreAims = g_pvpDeathFlashes = g_pvpDeathAvoids = 0;
    for (int i = 0; i < 4; i++)
    {
        g_pvpTeamSave[i] = false;
        g_pvpTeamEcoRound[i] = -1;
    }
    g_pvpBombPlantedAt = -100;
    g_pvpEcoSaves = g_pvpRetakeWaits = g_pvpPostPlants = 0;
    g_pvpPlayers.clear();
    g_pvpSnap.clear();
    g_pvpPlayersAt = -1;
    g_pvpNadesAt = -100;
    g_pvpTradeAt = -100;
    for (float& t : g_pvpTeamNadeAt)
        t = -100;
    PsResetMap();
}

static void PvpOnDisconnect(void* e)
{
    if (!e)
        return;
    g_pvpBots.erase(e);
    for (auto& kv : g_pvpBots)
    {
        PvpBot& b = kv.second;
        b.seen.erase(e);
        if (b.mood.scanTarget == e)
            b.mood.scanTarget = nullptr;
        if (b.mood.scanNoticing == e)
            b.mood.scanNoticing = nullptr;
        if (b.mood.lastFireTarget == e)
            b.mood.lastFireTarget = nullptr;
        if (b.view.about == e)
            b.view.about = nullptr;
        if (b.plan.enemy == e)
        {
            b.plan.enemy = nullptr;
            b.plan.kind = PLAN_NONE;
        }
        if (b.plan.follow == e)
        {
            b.plan.follow = nullptr;
            if (b.plan.kind == PLAN_FOLLOW)
                b.plan.kind = PLAN_HOLD;
        }
        if (b.mood.buddy == e)
            b.mood.buddy = nullptr;
    }
}

static bool PvpMode()
{
    int m = GameMode();
    return m >= 0 && m <= 7 && !CoopMode();
}

static bool PvpFfa()
{
    int m = GameMode();
    return m == 1 || m == 4;
}

static bool PvpRoundMode()
{
    int m = GameMode();
    return (m == 0 || m == 3 || m == 6 || m == 7) && !CoopMode();
}

static bool PvpRespawnMode()
{
    int m = GameMode();
    return (m == 1 || m == 2 || m == 4 || m == 5) && !CoopMode();
}

static void PvpEnsurePlayers(float now)
{
    if (now == g_pvpPlayersAt)
        return;
    g_pvpPlayersAt = now;
    g_pvpPlayers.clear();
    g_pvpSnap.clear();
    auto entOf = (EntityOfIndexFn)((void**)(MP_ENGFUNCS + g_mpDelta))[ENG_PENTITYOFENTINDEX];
    int maxClients = *(int*)((DWORD)*g_pGlobals + GV_MAXCLIENTS);
    for (int i = 1; i <= maxClients && i <= 64; i++)
    {
        void* e = entOf(i);
        if (!e)
            continue;
        unsigned char* v = Vars(e);
        int flags = F<int>(v, EV_FLAGS);
        if (!(flags & FL_CLIENT))
            continue;
        g_pvpPlayers.push_back(e);
        PvpPlayerSnap snap;
        snap.edict = e;
        snap.origin = Origin(e);
        snap.eye = Eye(e);
        snap.aimPt = AimPoint(e);
        snap.vel = Vec((float*)(v + EV_VELOCITY));
        snap.fwd = Forward(F<float>(v, EV_VANGLE), F<float>(v, EV_VANGLE + 4));
        snap.health = F<float>(v, EV_HEALTH);
        snap.team = TeamOf(e);
        snap.flags = flags;
        snap.alive = Alive(e);
        snap.isBot = (flags & FL_FAKECLIENT) != 0;
        if (snap.isBot)
        {
            BotState* es = FindBotState(e);
            snap.firing = es && es->wasFiring;
        }
        else
        {
            V3 punch = Vec((float*)(v + EV_PUNCHANGLE));
            snap.firing = fabsf(punch.x) + fabsf(punch.y) > 0.3f;
        }
        g_pvpSnap.push_back(snap);
    }
}

template <class Fn> static void PvpForPlayers(V3 center, float radius, Fn fn)
{
    PvpEnsurePlayers(Now());
    float r2 = radius * radius;
    for (void* e : g_pvpPlayers)
    {
        V3 d = Origin(e) - center;
        if (d.x * d.x + d.y * d.y + d.z * d.z <= r2)
            fn(e);
    }
}

static bool PvpIsEnemy(void* bot, void* e, int team)
{
    if (e == bot)
        return false;
    if (PvpFfa())
        return true;
    int t = TeamOf(e);
    return t > 0 && t != team;
}

static bool PvpGunInHand(void* bot)
{
    const char* m = String(F<int>(Vars(bot), EV_WEAPONMODEL));
    if (!m || !*m)
        return false;
    char buf[128];
    size_t i = 0;
    for (; i + 1 < sizeof(buf) && m[i]; i++)
        buf[i] = (char)tolower((unsigned char)m[i]);
    buf[i] = 0;
    for (const char* no : { "knife", "grenade", "flashbang", "smoke", "c4", "bomb", "hegren" })
        if (strstr(buf, no))
            return false;
    return true;
}

static int PvpTier(void* bot, BotState* stHint = nullptr)
{
    BotState* st = stHint ? stHint : FindBotState(bot);
    MatchBot* rb = st ? RoomBotOf(bot, *st) : nullptr;
    float d = rb && rb->skill >= 0 ? (float)rb->skill : cfg.skill >= 0 ? (float)cfg.skill : g_difficulty;
    d = d < 0 ? 0 : d > 7 ? 7 : d;
    return (int)(d + 0.5f);
}

static float PvpSpotScale(int tier)   // noticing: x1.45 on Easy .. x0.54 on Elite
{
    return 1.45f - 0.13f * tier;
}

static float PvpMemoryScale(int tier) // keeping track: x0.7 on Easy .. x1.19 on Elite
{
    return 0.7f + 0.07f * tier;
}

static void PvpApplyView(unsigned char* v, float* aim)
{
    float* va = (float*)(v + EV_VANGLE);
    float* ang = (float*)(v + EV_ANGLES);
    va[0] = aim[0];
    va[1] = aim[1];
    va[2] = 0;
    ang[0] = aim[0] / -3.0f;
    ang[1] = aim[1];
    ang[2] = 0;
}

static bool PvpCarries(void* bot, const char* what);

static void PvpReport(float now)
{
    if (now < g_pvpNextReport && now > g_pvpNextReport - 120.0f)
        return;
    if (g_pvpNextReport > 0 && (g_pvpSpots || g_pvpTakeovers))
        Log("pvp control: %d enemies spotted (%.2f s on average, %d in the dark), %d takeovers of the aim; players' light "
            "levels %d..%d; lost sight: %d hold, %d wait, %d follow, %d push (%d pre-fired, %d after a hold or wait), %d flank", g_pvpSpots,
            g_pvpSpots ? g_pvpSpotSum / g_pvpSpots : 0.0f, g_pvpDark, g_pvpTakeovers, g_pvpLightMax < 0 ? -1 : g_pvpLightMin,
            g_pvpLightMax, g_pvpPlans[PLAN_HOLD], g_pvpPlans[PLAN_WAIT], g_pvpPlans[PLAN_FOLLOW], g_pvpPlans[PLAN_PUSH], g_pvpPrefires,
            g_pvpEscalations, g_pvpPlans[PLAN_FLANK]);
    if (g_pvpNextReport > 0 && (g_pvpHeardSteps || g_pvpHeardShots || g_pvpCallouts || g_pvpPlans[PLAN_SEARCH]))
        Log("pvp control: heard %d footsteps, %d gunfire; %d callouts; %d investigate, %d listen, %d search",
            g_pvpHeardSteps, g_pvpHeardShots, g_pvpCallouts, g_pvpPlans[PLAN_INVESTIGATE], g_pvpPlans[PLAN_LISTEN],
            g_pvpPlans[PLAN_SEARCH]);
    g_pvpHeardSteps = g_pvpHeardShots = g_pvpCallouts = 0;
    for (int k = PLAN_INVESTIGATE; k < PLAN_KINDS; k++)
        g_pvpPlans[k] = 0;
    if (g_pvpNextReport > 0 && (g_pvpSuppressions || g_pvpReloads || g_pvpHurtCovers))
        Log("pvp control: %d suppressed, %d flinches; %d reloads in a fight, %d of them in cover; %d fell back to cover hurt",
            g_pvpSuppressions, g_pvpFlinches, g_pvpReloads, g_pvpReloadsCovered, g_pvpHurtCovers);
    g_pvpSuppressions = g_pvpFlinches = g_pvpReloads = g_pvpReloadsCovered = g_pvpHurtCovers = 0;
    if (g_pvpNextReport > 0 && (g_pvpSpotCallouts || g_pvpTrades || g_pvpKills || g_pvpDeaths))
    {
        float conf = 0, tilt = 0;
        int n = 0;
        for (auto& kv : g_pvpBots)
            if (Alive(kv.first) && now - kv.second.mood.lastCmd < 2.0f)
                conf += kv.second.mood.confidence, tilt += kv.second.mood.tilt, n++;
        Log("pvp control: %d spot callouts, %d trades; %d kills, %d deaths seen; confidence %.2f, tilt %.2f on average",
            g_pvpSpotCallouts, g_pvpTrades, g_pvpKills, g_pvpDeaths, n ? conf / n : 0.0f, n ? tilt / n : 0.0f);
    }
    g_pvpSpotCallouts = g_pvpTrades = g_pvpKills = g_pvpDeaths = 0;
    if (g_pvpNextReport > 0)
    {
        int alive = 0, he = 0, flash = 0, smoke = 0;
        for (auto& kv : g_pvpBots)
        {
            if (!Alive(kv.first) || now - kv.second.mood.lastCmd > 2.0f)
                continue;
            alive++;
            he += PvpCarries(kv.first, "hegrenade");
            flash += PvpCarries(kv.first, "flashbang");
            smoke += PvpCarries(kv.first, "smokegrenade");
        }
        if (alive)
            Log("pvp control: %d living bots carry %d HE, %d flash, %d smoke", alive, he, flash, smoke);
    }
    if (g_pvpNextReport > 0 && (g_pvpThrowsHe || g_pvpThrowsFlash || g_pvpThrowsSmoke || g_pvpEvades || g_pvpTurnAways))
        Log("pvp control: grenades thrown: %d HE, %d flash, %d smoke (%d by bots); %d ran from an HE, %d turned from a flash",
            g_pvpThrowsHe, g_pvpThrowsFlash, g_pvpThrowsSmoke, g_pvpThrowsByBots, g_pvpEvades, g_pvpTurnAways);
    if (g_pvpNextReport > 0 && g_pvpBlinded)
        Log("pvp control: %d bots blinded by flashbangs", g_pvpBlinded);
    g_pvpThrowsHe = g_pvpThrowsFlash = g_pvpThrowsSmoke = g_pvpThrowsByBots = g_pvpEvades = g_pvpTurnAways = g_pvpBlinded = 0;
    if (g_pvpNextReport > 0 && (g_pvpNadeTries || g_pvpNadeBought))
        Log("pvp control: botassist's throws: %d tried, %d let go, %d gave up, %d with no clear arc; grenades bought at round start: %d",
            g_pvpNadeTries, g_pvpNadeThrown, g_pvpNadeAborts, g_pvpNadeNoArc, g_pvpNadeBought);
    g_pvpNadeTries = g_pvpNadeThrown = g_pvpNadeAborts = g_pvpNadeNoArc = g_pvpNadeBought = 0;
    if (g_pvpNextReport > 0 && (g_pvpRoles[PLAN_ANCHOR] || g_pvpRoles[PLAN_INFO] || g_pvpRoles[PLAN_TO_SITE] ||
                                g_pvpRoles[PLAN_LET_LEAD] || g_pvpRoles[PLAN_LURK] || g_pvpRoles[PLAN_BUDDY]))
        Log("pvp control: round roles: %d CT anchors, %d CT info pushes, %d CTs to their site, %d careful Ts letting a bolder one lead, %d lurks, %d support buddies",
            g_pvpRoles[PLAN_ANCHOR], g_pvpRoles[PLAN_INFO], g_pvpRoles[PLAN_TO_SITE], g_pvpRoles[PLAN_LET_LEAD],
            g_pvpRoles[PLAN_LURK], g_pvpRoles[PLAN_BUDDY]);
    for (int& r : g_pvpRoles)
        r = 0;
    if (g_pvpNextReport > 0 &&
        (!g_pvpDeathSpots[1].empty() || !g_pvpDeathSpots[2].empty() || g_pvpDeathPreAims || g_pvpDeathFlashes || g_pvpDeathAvoids))
        Log("pvp control: death spots: %d active (%d T, %d CT), %d pre-aims, %d flashes, %d routes avoided",
            (int)(g_pvpDeathSpots[1].size() + g_pvpDeathSpots[2].size()), (int)g_pvpDeathSpots[1].size(),
            (int)g_pvpDeathSpots[2].size(), g_pvpDeathPreAims, g_pvpDeathFlashes, g_pvpDeathAvoids);
    g_pvpDeathPreAims = g_pvpDeathFlashes = g_pvpDeathAvoids = 0;
    if (g_pvpNextReport > 0 && (g_pvpEcoSaves || g_pvpRetakeWaits || g_pvpPostPlants))
        Log("pvp control: round sense: %d eco saves, %d retake groups, %d post-plant holds", g_pvpEcoSaves,
            g_pvpRetakeWaits, g_pvpPostPlants);
    g_pvpEcoSaves = g_pvpRetakeWaits = g_pvpPostPlants = 0;
    if (g_pvpNextReport > 0)
        Log("pvp control: time (ms a second): %s %.1f, %s %.1f, %s %.1f, %s %.1f, %s %.1f, %s %.1f", g_pvpTNames[0],
            g_pvpT[0] * 1000.0 / 60.0, g_pvpTNames[1], g_pvpT[1] * 1000.0 / 60.0, g_pvpTNames[2], g_pvpT[2] * 1000.0 / 60.0,
            g_pvpTNames[3], g_pvpT[3] * 1000.0 / 60.0, g_pvpTNames[4], g_pvpT[4] * 1000.0 / 60.0, g_pvpTNames[5],
            g_pvpT[5] * 1000.0 / 60.0);
    if (g_pvpNextReport > 0 && (g_cornerGlances || g_cornerPassed))
        Log("pvp control: corners: %d glances at hiding spots, %d spots cleared by walking past, %d not in sight when "
            "chosen, %d left to a teammate who just cleared them (%u hiding spots on the map)",
            g_cornerGlances, g_cornerPassed, g_cornerBlocked, g_cornerTeamSkips, (unsigned)g_navSpots.size());
    g_cornerGlances = g_cornerPassed = g_cornerBlocked = g_cornerTeamSkips = 0;
    for (double& t : g_pvpT)
        t = 0;
    if (g_pvpNextReport > 0 && g_pvpHeldStock)
        Log("pvp control: the game's AI's trigger held %d times (no enemy botassist had noticed)", g_pvpHeldStock);
    g_pvpHeldStock = 0;
    for (int& k : g_pvpPlans)
        k = 0;
    g_pvpPrefires = 0;
    g_pvpEscalations = 0;
    g_pvpSpots = g_pvpTakeovers = g_pvpDark = 0;
    g_pvpSpotSum = 0;
    g_pvpLightMin = 999;
    g_pvpLightMax = -1;
    g_pvpNextReport = now + 60.0f;
}
