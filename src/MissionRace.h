#pragma once

#include "MissionFile.h"

class HumanPlayer;

// Players drive through checkpoints in the same order, first player at the last one wins
class MissionRace final: public cxx::noncopyable
{
public:
    MissionRace(const MissionFile& missionFile);

    void Start();
    void Clear();
    void UpdateTick();

    bool HasCheckpoints() const { return !mCheckpoints.empty(); }
    // @returns true when all players are at the end of race
    bool IsFinished() const;
    // @param objectLine: Checkpoint, optional
    bool HasEveryonePassed(const MissionObjectLine* objectLine) const;
    // @returns true when first player has a better place
    bool IsAhead(int playerIndex, int otherPlayerIndex) const;
    // @returns negative value when player is not at the end of race
    int GetFinishTicks(int playerIndex) const { return mFinishTicks[playerIndex]; }

private:
    void PassCheckpoint(HumanPlayer* player, int playerIndex);

private:
    const MissionFile& mMissionFile;
    std::vector<const MissionObjectLine*> mCheckpoints; // last one is finish
    int mPassedCounts[GAME_MAX_PLAYERS] {}; // number of checkpoints that player passed
    int mFinishTicks[GAME_MAX_PLAYERS] {};
    int mTicks = 0; // since start of race
};
