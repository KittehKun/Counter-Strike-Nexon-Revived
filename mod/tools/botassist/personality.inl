// The bots' personalities. Each of botassist's bots gets six traits, 0..1, made from its name: the same bot (the room's
// "Viktor") plays the same way every match, and two bots of the same room don't. A bot renamed (the room's AI players
// are named after they join) gets the traits of its new name. Logged once a bot with ai_debug on (botassist_ai.log),
// and the console's ai_personalities prints them.
// Helpers for testing (console): ai_personality <name|all> <preset | trait value | reset> sets a bot's traits by hand
// (kept for the session, by name); ai_why [name] says what each bot does now and the last choice its personality made;
// at the end of each match a summary per bot goes to botassist.log (ai_summary prints the one so far).
// - aggression: pushes on, falls back late, roams far, raids sooner alone;
// - caution: the other way (falls back early, stays near its shelter, backs off from what comes close sooner);
// - patience: waits longer for its team before a raid, stays on one spot longer when it holds;
// - teamwork: raids with a teammate rather than alone;
// - aim: its aim error, the overshoot of a snap to a new target and the spread between shots;
// - reaction: the time from seeing something to the first shot.
// Read in every mode: the aim, reaction and back-off of the bots botassist drives (Drive, PsAim), and the BotProfile of
// the game's own bots (aggression, teamwork, skill, reaction, attack delay: ApplyRoomSkill, botassist.cpp); Zombie
// Shelter's choices too (zombie_shelter.inl: falling back, roaming, helping, raids). They bend the bot's choices, never
// the checks that keep it alive: the zombie nests' reach and the routes past them (issue #76) stay in charge.

enum PsArchetype
{
    PS_RUSHER = 0,
    PS_ANCHOR = 1,
    PS_LURKER = 2,
    PS_SUPPORT = 3,
    PS_BALANCED = 4
};

struct Personality
{
    float aggression = 0.5f, caution = 0.5f, patience = 0.5f, teamwork = 0.5f, aim = 0.5f, reaction = 0.5f;
    int archetype = PS_BALANCED;
    std::string name;     // the name it was made from
    bool logged = false;  // written to botassist_ai.log
    float seen = -100;    // last asked for (ai_personalities lists the bots of now)
    std::string why;      // the last choice its personality made (PsWhy), and when
    float whyAt = -100;
};
static std::unordered_map<void*, Personality> g_personality; // by bot edict
static std::map<std::string, Personality> g_psOverride; // ai_personality: traits set by hand, by name (lower case)

// what each bot did in this match, by name (the summary at its end)
struct PsStats
{
    std::map<std::string, float> time; // seconds per task
    std::string doing;
    float doingAt = -1;
    int fallBacks = 0, helps = 0, raidsAlone = 0, raidsTogether = 0, aimed = 0, onTarget = 0;
};
static std::map<std::string, PsStats> g_psStats;
static float g_psMatchStart = -1;
static std::string g_psMatchMap;
static int g_psMatchLevel = -1;

// a trait from the name's hash: the mean of two draws (most bots middling, a few at the ends)
static float PsDraw(unsigned& h)
{
    auto next = [&]() {
        h ^= h << 13;
        h ^= h >> 17;
        h ^= h << 5;
        return (h & 0xffff) / 65535.0f;
    };
    return (next() + next()) * 0.5f;
}

static float PsClamp(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static float PsRange(unsigned& h, float lo, float hi)
{
    return PsClamp(lo + (hi - lo) * PsDraw(h));
}

// a word for the log: archetype + standout traits
static std::string PsKind(const Personality& p)
{
    std::string s;
    auto add = [&](const char* w) {
        if (!s.empty())
            s += ", ";
        s += w;
    };
    bool isRusher = p.aggression >= 0.70f && p.caution <= 0.35f;
    bool isAnchor = p.caution >= 0.68f && p.aggression <= 0.35f && p.patience >= 0.65f;
    bool isLurker = p.teamwork <= 0.35f && p.patience >= 0.62f && !isAnchor;
    bool isSupport = p.teamwork >= 0.70f && p.caution >= 0.48f && !isRusher;
    if (isRusher)
        add("rusher");
    else if (isAnchor)
        add("anchor");
    else if (isLurker)
        add("lurker");
    else if (isSupport)
        add("support");
    else if (p.aggression > 0.62f && p.caution < 0.45f)
        add("hothead");
    else if (p.caution > 0.62f && p.aggression < 0.45f)
        add("careful");
    else
        add("balanced");

    if (p.teamwork > 0.62f && !isSupport)
        add("team player");
    else if (p.teamwork < 0.38f && !isLurker)
        add("lone wolf");
    if (p.patience > 0.65f && !isAnchor && !isLurker)
        add("patient");
    else if (p.patience < 0.35f && !isRusher)
        add("restless");
    if (p.aim > 0.65f)
        add("sharp aim");
    else if (p.aim < 0.35f)
        add("shaky aim");
    if (p.reaction > 0.65f)
        add("quick");
    else if (p.reaction < 0.35f)
        add("slow to react");
    return s;
}

static void PsLog(void* bot, Personality& p)
{
    if (p.logged || !g_aiDebug)
        return;
    p.logged = true;
    AiLog("personality '%s': aggression %.2f, caution %.2f, patience %.2f, teamwork %.2f, aim %.2f, reaction %.2f (%s)",
          p.name.c_str(), p.aggression, p.caution, p.patience, p.teamwork, p.aim, p.reaction, PsKind(p).c_str());
}

static std::string PsLower(std::string s)
{
    for (auto& c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

static Personality& PersonalityOf(void* bot)
{
    static Personality none;
    if (!bot)
        return none;
    const char* n = String(F<int>(Vars(bot), EV_NETNAME));
    if (!n)
        n = "";
    Personality& p = g_personality[bot];
    if (p.name != n)
    {
        std::string name = n;
        p = Personality();
        p.name = name;
        unsigned h = 2166136261u; // FNV-1a of the name (case-blind), never 0 for the xorshift
        for (char c : name)
            h = (h ^ (unsigned char)tolower((unsigned char)c)) * 16777619u;
        if (!h)
            h = 1;
        for (int i = 0; i < 3; i++)
            PsDraw(h);
        // 5 distinct archetypes (~20% each) chosen deterministically from the name hash
        int archetype = (int)((h >> 8) % 5u);
        p.archetype = archetype;
        switch (archetype)
        {
        case 0: // Rusher
            p.aggression = PsRange(h, 0.72f, 0.95f);
            p.caution = PsRange(h, 0.08f, 0.30f);
            p.patience = PsRange(h, 0.12f, 0.35f);
            p.teamwork = PsRange(h, 0.35f, 0.65f);
            break;
        case 1: // Anchor
            p.aggression = PsRange(h, 0.10f, 0.32f);
            p.caution = PsRange(h, 0.70f, 0.95f);
            p.patience = PsRange(h, 0.68f, 0.95f);
            p.teamwork = PsRange(h, 0.45f, 0.80f);
            break;
        case 2: // Lurker
            p.aggression = PsRange(h, 0.45f, 0.70f);
            p.caution = PsRange(h, 0.40f, 0.68f);
            p.patience = PsRange(h, 0.65f, 0.92f);
            p.teamwork = PsRange(h, 0.08f, 0.32f);
            break;
        case 3: // Support
            p.aggression = PsRange(h, 0.28f, 0.52f);
            p.caution = PsRange(h, 0.50f, 0.76f);
            p.patience = PsRange(h, 0.45f, 0.72f);
            p.teamwork = PsRange(h, 0.72f, 0.96f);
            break;
        default: // Balanced
            p.aggression = PsRange(h, 0.35f, 0.65f);
            p.caution = PsRange(h, 0.35f, 0.65f);
            p.patience = PsRange(h, 0.35f, 0.65f);
            p.teamwork = PsRange(h, 0.35f, 0.65f);
            break;
        }
        p.aim = PsRange(h, 0.15f, 0.90f);
        p.reaction = PsRange(h, 0.15f, 0.90f);
        auto o = g_psOverride.find(PsLower(name));
        if (o != g_psOverride.end())
        {
            p.aggression = o->second.aggression, p.caution = o->second.caution, p.patience = o->second.patience;
            p.teamwork = o->second.teamwork, p.aim = o->second.aim, p.reaction = o->second.reaction;
            if (p.aggression >= 0.7f && p.caution <= 0.35f)
                p.archetype = PS_RUSHER;
            else if (p.caution >= 0.7f && p.patience >= 0.65f)
                p.archetype = PS_ANCHOR;
            else if (p.teamwork <= 0.35f && p.patience >= 0.6f)
                p.archetype = PS_LURKER;
            else if (p.teamwork >= 0.7f)
                p.archetype = PS_SUPPORT;
            else
                p.archetype = PS_BALANCED;
        }
    }
    p.seen = Now();
    PsLog(bot, p);
    return p;
}

static void PsOnDisconnect(void* bot)
{
    if (bot)
        g_personality.erase(bot);
}

static void PsResetMap()
{
    g_personality.clear();
}

// -1..1: how far it leans to pushing on (+) or holding back (-)
static float PsBold(const Personality& p)
{
    float v = (p.aggression - p.caution) * 2.0f;
    return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
}

// its aim: the room's skill bent by its aim and reaction (0.6x..1.4x the error, 0.55x..1.45x the reaction time)
static void PsAim(void* bot, Skill& s)
{
    const Personality& p = PersonalityOf(bot);
    float err = 1.4f - 0.8f * p.aim;
    s.error *= err;
    s.flick *= err;
    s.spread *= err;
    s.settle *= 1.3f - 0.6f * p.aim;
    s.reaction *= 1.45f - 0.9f * p.reaction;
    s.recoil = PsClamp(s.recoil * (0.8f + 0.4f * p.aim));
    // patient: shorter bursts at long range (the recoil settles), restless: longer
    s.burst *= 1.3f - 0.6f * p.patience;
}

static PsStats* PsStatsOf(void* bot)
{
    Personality& p = PersonalityOf(bot);
    return p.name.empty() ? nullptr : &g_psStats[p.name];
}

static std::string PsFmt(const char* fmt, ...)
{
    char line[600];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    return line;
}

// the last choice its personality made: for ai_why, and botassist_ai.log with ai_debug on
static void PsWhy(void* bot, const char* fmt, ...)
{
    char line[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    Personality& p = PersonalityOf(bot);
    p.why = line;
    p.whyAt = Now();
    AiLog("personality '%s': %s", p.name.c_str(), line);
}

// what it does now (the mode's task name), each think: the time goes to what it did since the last call
static void PsDoing(void* bot, const char* what)
{
    PsStats* s = PsStatsOf(bot);
    if (!s)
        return;
    float now = Now();
    if (s->doingAt >= 0 && now > s->doingAt && !s->doing.empty())
        s->time[s->doing] += (std::min)(now - s->doingAt, 2.0f);
    s->doing = what;
    s->doingAt = now;
}

// the aim's frames: aimed at its target, and of them the line of fire on it
static void PsAimed(void* bot, bool on)
{
    if (PsStats* s = PsStatsOf(bot))
    {
        s->aimed++;
        s->onTarget += on;
    }
}

static std::string PsSince(float at)
{
    float d = Now() - at;
    return d < 0 || at < 0 ? std::string() : d < 90 ? PsFmt("%.0f s ago", d) : PsFmt("%.0f min ago", d / 60.0f);
}

// one line per bot: its kind, the time per task (most first), falls back, helps, raids, its aim
static void PsSummary(bool toConsole, const char* why)
{
    if (g_psStats.empty())
    {
        if (toConsole)
            Con("ai_summary: no bot did anything yet in this match\n");
        return;
    }
    float minutes = g_psMatchStart >= 0 && Now() > g_psMatchStart ? (Now() - g_psMatchStart) / 60.0f : 0;
    Log("bots' match summary (%s, %s, %.0f min):", g_psMatchMap.c_str(), why, minutes);
    if (toConsole)
        Con("bots' match summary (%s, %.0f min so far; also in botassist.log):\n", g_psMatchMap.c_str(), minutes);
    for (auto& kv : g_psStats)
    {
        const PsStats& s = kv.second;
        float total = 0;
        std::vector<std::pair<float, std::string>> by;
        for (auto& t : s.time)
        {
            total += t.second;
            by.push_back({ t.second, t.first });
        }
        std::sort(by.begin(), by.end(), [](const std::pair<float, std::string>& a, const std::pair<float, std::string>& b) {
            return a.first > b.first;
        });
        std::string tasks;
        for (size_t i = 0; i < by.size() && i < 4; i++)
            tasks += PsFmt("%s%s %.0f%%", i ? ", " : "", by[i].second.c_str(), total > 0 ? by[i].first * 100.0f / total : 0.0f);
        std::string kind = "?";
        for (auto& pk : g_personality)
            if (pk.second.name == kv.first)
                kind = PsKind(pk.second);
        std::string line = PsFmt("  %-10s [%s] %s; fell back %d, helped %d, raids %d alone / %d together, on target %.0f%% of %d aimed frames",
                                 kv.first.c_str(), kind.c_str(), tasks.empty() ? "-" : tasks.c_str(), s.fallBacks, s.helps, s.raidsAlone,
                                 s.raidsTogether, s.aimed ? s.onTarget * 100.0f / s.aimed : 0.0f, s.aimed);
        Log("%s", line.c_str());
        if (toConsole)
            Con("%s\n", line.c_str());
    }
}

// every frame: a match of a mode that reads the personalities (active), whether the game says it's over (the CSO match
// object's flag), and the summary once at its end: when it's over (back in the lobby the frames stop, so the summary
// never came when it waited for the mode to end, 2026-11-29), else at the next map or when the mode ends
static void PsFrame(bool active, bool over)
{
    static bool was = false, done = false;
    if (active && (!was || g_psMatchLevel != g_nav.level))
    {
        if (was && !done)
            PsSummary(false, "the map changed");
        g_psStats.clear();
        g_psMatchStart = Now();
        g_psMatchMap = g_nav.map;
        g_psMatchLevel = g_nav.level;
        done = false;
    }
    // (not a flag left from before the match: some modes read the same object's bytes another way, so only after a minute
    // of bots doing things)
    else if (active && over && !done && !g_psStats.empty() && Now() - g_psMatchStart > 60.0f)
    {
        PsSummary(false, "the match ended");
        done = true;
    }
    else if (!active && was && !done)
    {
        PsSummary(false, "the mode ended");
        done = true;
    }
    if (active && g_psMatchMap.empty())
        g_psMatchMap = g_nav.map; // (the mesh loads after the match starts: the summary's map was empty, 2026-11-29)
    was = active;
}

static bool PsCurrent(const Personality& p)
{
    float now = Now();
    return !p.name.empty() && now - p.seen <= 10.0f && now >= p.seen;
}

// ai_why [name]: what each bot does now and the last choice its personality made
static void CmdAiWhy()
{
    const char* a = g_CmdArgv(1);
    std::string want = a ? PsLower(a) : "";
    int n = 0;
    for (auto& kv : g_personality)
    {
        const Personality& p = kv.second;
        if (!PsCurrent(p) || (!want.empty() && PsLower(p.name).compare(0, want.size(), want)))
            continue;
        auto st = g_psStats.find(p.name);
        std::string doing = st != g_psStats.end() && !st->second.doing.empty() ? st->second.doing : "-";
        std::string last = p.why.empty() ? "" : " | last choice: " + p.why + " (" + PsSince(p.whyAt) + ")";
        Con("%-10s [%s] %s%s\n", p.name.c_str(), PsKind(p).c_str(), doing.c_str(), last.c_str());
        n++;
    }
    if (!n)
        Con(want.empty() ? "ai_why: no bot has thought yet in this match\n" : "ai_why: no bot called that now\n");
}

static void CmdAiSummary()
{
    PsSummary(true, "asked for");
}

// ai_personality <name|all> <preset | trait value | reset>
static void CmdAiPersonality()
{
    const char* a1 = g_CmdArgv(1);
    const char* a2 = g_CmdArgv(2);
    const char* a3 = g_CmdArgv(3);
    if (!a1 || !*a1 || !a2 || !*a2)
    {
        Con("ai_personality <name|all> <preset|reset>  or  ai_personality <name|all> <trait> <0..1>\n"
            "  presets: hothead, careful, teamplayer, lonewolf, patient, restless, sharp, shaky\n"
            "  traits: aggression, caution, patience, teamwork, aim, reaction (ai_personalities lists the bots)\n");
        return;
    }
    std::string who = PsLower(a1), what = PsLower(a2);
    std::vector<Personality*> bots;
    for (auto& kv : g_personality)
        if (PsCurrent(kv.second) && (who == "all" || !PsLower(kv.second.name).compare(0, who.size(), who)))
            bots.push_back(&kv.second);
    if (bots.empty())
    {
        Con("ai_personality: no bot called '%s' now\n", a1);
        return;
    }
    for (Personality* p : bots)
    {
        std::string key = PsLower(p->name);
        if (what == "reset")
        {
            g_psOverride.erase(key);
            p->name.clear(); // made again from its name at its next think
            Con("%s: back to its own traits\n", key.c_str());
            continue;
        }
        Personality o = *p;
        auto it = g_psOverride.find(key);
        if (it != g_psOverride.end())
            o = it->second;
        float* trait = what == "aggression" ? &o.aggression
                     : what == "caution"    ? &o.caution
                     : what == "patience"   ? &o.patience
                     : what == "teamwork"   ? &o.teamwork
                     : what == "aim"        ? &o.aim
                     : what == "reaction"   ? &o.reaction
                                            : nullptr;
        if (trait)
        {
            if (!a3 || !*a3)
            {
                Con("ai_personality: a value from 0 to 1 after %s\n", a2);
                return;
            }
            *trait = PsClamp((float)atof(a3));
        }
        else if (what == "hothead")
            o.aggression = 0.95f, o.caution = 0.05f;
        else if (what == "careful")
            o.aggression = 0.05f, o.caution = 0.95f;
        else if (what == "teamplayer")
            o.teamwork = 0.95f;
        else if (what == "lonewolf")
            o.teamwork = 0.05f;
        else if (what == "patient")
            o.patience = 0.95f;
        else if (what == "restless")
            o.patience = 0.05f;
        else if (what == "sharp")
            o.aim = 0.95f, o.reaction = 0.95f;
        else if (what == "shaky")
            o.aim = 0.05f, o.reaction = 0.05f;
        else
        {
            Con("ai_personality: no preset or trait '%s' (ai_personality alone lists them)\n", a2);
            return;
        }
        g_psOverride[key] = o;
        p->aggression = o.aggression, p->caution = o.caution, p->patience = o.patience;
        p->teamwork = o.teamwork, p->aim = o.aim, p->reaction = o.reaction;
        Con("%s: aggression %.2f, caution %.2f, patience %.2f, teamwork %.2f, aim %.2f, reaction %.2f (%s)\n", p->name.c_str(),
            p->aggression, p->caution, p->patience, p->teamwork, p->aim, p->reaction, PsKind(*p).c_str());
        Log("ai_personality: %s set by hand (%s)", p->name.c_str(), PsKind(*p).c_str());
    }
}

static void CmdAiPersonalities()
{
    int n = 0;
    for (auto& kv : g_personality)
    {
        const Personality& p = kv.second;
        if (!PsCurrent(p))
            continue;
        Con("%-16s aggression %.2f  caution %.2f  patience %.2f  teamwork %.2f  aim %.2f  reaction %.2f  (%s)\n", p.name.c_str(),
            p.aggression, p.caution, p.patience, p.teamwork, p.aim, p.reaction, PsKind(p).c_str());
        n++;
    }
    if (!n)
        Con("ai_personalities: no bot has thought yet in this match\n");
}
