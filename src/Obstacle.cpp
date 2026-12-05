#include "stdafx.h"
#include "Obstacle.h"
#include "TimeManager.h"
#include "SpriteManager.h"
#include "PhysicsManager.h"
#include "GameMapManager.h"
#include "GameObjectsManager.h"
#include "CarnageGame.h"
#include "GameCheatsWindow.h"

static const int MapHeightFixed = MAP_LAYERS_COUNT * MAP_BLOCK_TEXTURE_DIMS * FIXED_ONE;
static const int MapLastBlockFixed = (MAP_DIMENSIONS - 1) * MAP_BLOCK_TEXTURE_DIMS * FIXED_ONE;
static const int MapLastPixelFixed = (MAP_DIMENSIONS * MAP_BLOCK_TEXTURE_DIMS - 1) * FIXED_ONE;
static const int GroundSearchOffset = 32 * FIXED_ONE; // ground search starts above object
static const int MinGroundZ = 63 * FIXED_ONE; // objects stay below top map layer
static const int FlySpeed = 5 * FIXED_ONE; // up or down, each tick
static const int MaxSpeed = 48; // pixels per tick

// z goes down from top of map
static float ZToHeight(int positionZ)
{
    return Convert::FixedToMeters(MapHeightFixed - positionZ);
}

static int HeightToZ(float height)
{
    return MapHeightFixed - Convert::MetersToFixed(height);
}

static int GetHalfPixels(float meters)
{
    return Convert::MetersToPixels(meters) >> 1;
}

// position stays on map
static int ClampPosition(int value)
{
    if (value < 0)
        return 0;

    return (value > MapLastBlockFixed) ? MapLastPixelFixed : value;
}

static glm::ivec2 GetNextPosition(const glm::ivec2& position, int direction, int speed)
{
    glm::ivec2 nextPosition = position + Convert::Fix16ToVector(direction) * speed;
    return { ClampPosition(nextPosition.x), ClampPosition(nextPosition.y) };
}

static const MapBlockInfo* GetBlockAt(const glm::ivec2& position, int positionZ)
{
    return gGameMap.GetBlockInfo(Convert::FixedToBlocks(position.x), Convert::FixedToBlocks(position.y), INVERT_MAP_LAYER(Convert::FixedToBlocks(positionZ)));
}

// ground search goes down from block at searchZ
static int GetGroundZ(const glm::ivec2& position, int searchZ)
{
    int layer = std::min(INVERT_MAP_LAYER(Convert::FixedToBlocks(searchZ)), MAP_LAYERS_COUNT - 1);
    return HeightToZ(gGameMap.GetGroundHeight(Convert::FixedToMeters(position), layer, false));
}

// box length goes along direction, last point is center
static void GetBoxPoints(const glm::ivec2& center, int direction, int halfLength, int halfWidth, glm::ivec2 points[5])
{
    glm::ivec2 lengthOffset = Convert::Fix16ToVector(direction) * halfLength;
    glm::ivec2 widthOffset = Convert::Fix16ToVector(direction + 256) * halfWidth;
    points[0] = center + lengthOffset + widthOffset;
    points[1] = center + lengthOffset - widthOffset;
    points[2] = center - lengthOffset + widthOffset;
    points[3] = center - lengthOffset - widthOffset;
    points[4] = center;
}

static bool IsPointInBox(const glm::ivec2& point, const glm::ivec2& center, int direction, int halfLength, int halfWidth)
{
    glm::dvec2 offset(point - center);
    double length = glm::dot(offset, glm::dvec2(Convert::Fix16ToVector(direction))) / FIXED_ONE;
    double width = glm::dot(offset, glm::dvec2(Convert::Fix16ToVector(direction + 256))) / FIXED_ONE;
    return (std::fabs(length) <= halfLength * FIXED_ONE) && (std::fabs(width) <= halfWidth * FIXED_ONE);
}

static void KillPedestrian(Pedestrian* pedestrian, Obstacle* obstacle)
{
    if (pedestrian->IsDead())
        return;

    DamageInfo damageInfo;
    damageInfo.SetCarHitDamage(obstacle);
    pedestrian->DieFromDamage(damageInfo);
}

//////////////////////////////////////////////////////////////////////////

Obstacle::Obstacle(GameObjectID id, GameObjectInfo* desc) 
    : GameObject(eGameObjectClass_Obstacle, id)
    , mGameObjectDesc(desc)
{
    debug_assert(mGameObjectDesc);
    if (mGameObjectDesc)
    {
        mDrawSprite.mDrawOrder = mGameObjectDesc->mDrawOrder;
        mObjectFlags = mGameObjectDesc->mFlags;
    }
}

void Obstacle::UpdateFrame()
{
    float deltaTime = gTimeManager.mGameFrameDelta;
    if (mAnimationState.UpdateFrame(deltaTime))
    {
        SetSprite(mAnimationState.GetSpriteIndex(), 0);
    }
}

void Obstacle::DebugDraw(DebugRenderer& debugRender)
{
}

void Obstacle::HandleSpawn()
{
    debug_assert(mGameObjectDesc);

    mRemapClut = 0;

    mAnimationState.Clear();
    mAnimationState.mAnimDesc = mGameObjectDesc->mAnimationData;

    SetSprite(mAnimationState.GetSpriteIndex(), 0);

    mPosition = Convert::MetersToFixed(mTransform.GetPosition2());
    mPositionZ = HeightToZ(mTransform.mPosition.y);
    mRotation = Convert::AngleToFix16(-mTransform.mOrientation);
    mDirection = 0;
    mSpeed = 0;
    mState = (mGameObjectDesc->mStatus == 1) ? 7 : 1;
    mTickCounter = 0;
    mIsMoving = false;

    if (IsVehicleHitFlag())
    {
        // object with zero size is a point
        const float minHalfSize = 0.01f;
        glm::vec3 halfExtents(
            std::max(Convert::PixelsToMeters(GetHalfPixels(mGameObjectDesc->mHeight)), minHalfSize), 0.0f,
            std::max(Convert::PixelsToMeters(GetHalfPixels(mGameObjectDesc->mWidth)), minHalfSize));

        CollisionShape shapeData;
        shapeData.SetAsBox(halfExtents, glm::vec3());

        PhysicsBody* physicsBody = gPhysics.CreateBody(this, shapeData, PhysicsMaterial(), CollisionGroup_Obstacle,
            CollisionGroup_Car, ColliderFlags_None, PhysicsBodyFlags_Static);
        debug_assert(physicsBody);
        SetPhysics(physicsBody);
    }
}

bool Obstacle::ShouldCollide(GameObject* otherObject) const
{
    return IsSolid() && gGameCheatsWindow.mEnableObjectCollisions;
}

void Obstacle::Kick(int speed, int direction)
{
    int status = mGameObjectDesc->mStatus;
    if (((status != 0) && (status != 8) && (status != 9)) || IsSolid())
        return;

    mIsMoving = true;
    mDirection = (direction & 0x3FF);
    mSpeed = ((speed * 2) >> mGameObjectDesc->mWeight) - 1;
    // low objects slide less
    if (Convert::MetersToPixels(mGameObjectDesc->mDepth) < 6)
    {
        mSpeed >>= 2;
    }
    if (mSpeed == 0)
    {
        mSpeed = 1;
    }
    // weak push of heavy object moves it back
    if (mSpeed < 0)
    {
        mSpeed = -mSpeed;
        mDirection = (mDirection - 0x200) & 0x3FF;
    }
    if ((mSpeed > 4) && (mState == 1))
    {
        mState = 2;
        UpdateSprite();
    }
}

void Obstacle::UpdateMovement()
{
    const int halfLength = GetHalfPixels(mGameObjectDesc->mHeight);
    const int halfWidth = GetHalfPixels(mGameObjectDesc->mWidth);

    mSpeed = std::min(mSpeed, MaxSpeed);

    glm::ivec2 nextPosition = GetNextPosition(mPosition, mDirection, mSpeed);
    bool isInWater = (GetBlockAt(mPosition, mPositionZ)->mGroundType == eGroundType_Water);

    // buildings stop object
    glm::ivec2 nextPoints[5];
    GetBoxPoints(nextPosition, mDirection, halfLength, halfWidth, nextPoints);
    for (int icorner = 0; icorner < 4; ++icorner)
    {
        const glm::ivec2& corner = nextPoints[icorner];
        int cornerZ = GetGroundZ(corner, mPositionZ - GroundSearchOffset) - 1;
        if (GetBlockAt(corner, cornerZ)->mGroundType == eGroundType_Building)
        {
            mSpeed = 0;
            mState = 7;
            break;
        }
    }

    // flying object kills pedestrian, lightest objects stop at pedestrian
    if (Pedestrian* pedestrian = FindPedestrian(nextPosition))
    {
        if ((mState >= 8) && (mState < 26))
        {
            KillPedestrian(pedestrian, this);
        }
        if (!pedestrian->IsDead() && (mGameObjectDesc->mWeight == 0))
        {
            mSpeed = 0;
        }
    }

    int groundZ = std::max(GetGroundZ(mPosition, mPositionZ - GroundSearchOffset), MinGroundZ);
    mPosition = GetNextPosition(mPosition, mDirection, mSpeed);

    int prevState = mState;
    if ((prevState < 14) || (prevState > 20))
    {
        mPositionZ = groundZ;
    }

    // object turns while it rolls or falls, and turns back while it flies down
    if (prevState < 14)
    {
        mRotation = (mRotation + 0x40) & 0x3FF;
    }
    else if ((prevState >= 20) && (prevState < 26))
    {
        mRotation = (mRotation - 0x40) & 0x3FF;
    }

    // states 2-6 roll, 8-13 fall, 14-19 fly up, 20-25 fly down, 26-31 sink
    if (prevState < 27)
    {
        mState = prevState + 1;
    }
    switch (mState)
    {
        case 1: mState = 0; break;
        case 2: mState = 1; break;
        case 7: mState = 2; break;
        case 8: mState = 7; break;
        case 14: mState = 8; break;
        case 20: mState = 14; break;
        case 26: mState = 20; break;
    }
    if (mState > 25)
    {
        mSpeed = 2;
        if (mTickCounter > 5)
        {
            mTickCounter = 0;
            ++mState;
        }
    }
    UpdateSprite();

    // fall down
    if ((mPositionZ + (8 * FIXED_ONE) < groundZ) && ((mState < 14) || ((mState > 19) && (mState < 26))))
    {
        mPositionZ += FlySpeed;
        if (mState < 8)
        {
            mState = 8;
        }
    }

    // fly up
    if ((mState > 13) && (mState < 20))
    {
        mSpeed = 3;
        ++mTickCounter;
        mPositionZ -= FlySpeed;
        if ((16 - mGameObjectDesc->mWeight) - gCarnageGame.mGameRand.generate_int(7) <= mTickCounter)
        {
            mState = 20;
        }
        UpdateSprite();
    }

    // sinking ends, status 8 objects keep sinking
    if (mState > 30)
    {
        if (mGameObjectDesc->mStatus == 8)
        {
            mState = 26;
        }
        else
        {
            mState = 0;
            mSpeed = 0;
            SetPhysics(nullptr);
        }
    }

    // land
    bool isFlying = ((mState > 7) && (mState < 14)) || ((mState > 19) && (mState < 26));
    if (isFlying && (groundZ <= mPositionZ + (10 * FIXED_ONE)))
    {
        if (isInWater)
        {
            StartSinking();
        }
        else
        {
            if (Pedestrian* pedestrian = FindPedestrian(nextPosition))
            {
                KillPedestrian(pedestrian, this);
            }
            if (mState > 13)
            {
                if (mGameObjectDesc->mStatus == 0)
                {
                    mState = 7;
                }
            }
            else
            {
                mState = 7;
                mSpeed = 3;
                mTickCounter = 0;
            }
            UpdateSprite();
        }
        mPositionZ = groundZ;
    }

    mSpeed = std::max(mSpeed - 2, 0);

    // roll into water
    if (isInWater && (mState > 0) && (mState < 7))
    {
        StartSinking();
    }

    if (mSpeed == 0)
    {
        mIsMoving = false;
        // object stops on ground, below top map layer
        int stopZ = GetGroundZ(mPosition, mPositionZ - GroundSearchOffset);
        mPositionZ = (stopZ > MinGroundZ + FIXED_ONE) ? stopZ : (MinGroundZ - 1);

        // pedestrian pushes lightest objects
        Pedestrian* pedestrian = FindPedestrian(nextPosition);
        if (pedestrian && (mGameObjectDesc->mWeight == 0))
        {
            Kick(3, Convert::AngleToFix16(-pedestrian->mTransform.mOrientation));
        }
    }
    ++mTickCounter;

    SyncTransform();
}

Pedestrian* Obstacle::FindPedestrian(const glm::ivec2& position) const
{
    const int halfLength = GetHalfPixels(mGameObjectDesc->mHeight);
    const int halfWidth = GetHalfPixels(mGameObjectDesc->mWidth);
    const int pedestrianHalfSize = 2;

    glm::ivec2 points[5];
    GetBoxPoints(position, mDirection, halfLength, halfWidth, points);

    for (Pedestrian* pedestrian: gGameObjectsManager.mPedestriansList)
    {
        if (pedestrian->mCurrentCar || (pedestrian->mPhysicsBody == nullptr) || pedestrian->IsMarkedForDeletion())
            continue;

        // pedestrian is less than one block above or below
        if (std::abs(HeightToZ(pedestrian->mPhysicsBody->mPositionY) - mPositionZ) >= PIXELS_PER_MAP_UNIT * FIXED_ONE)
            continue;

        glm::ivec2 pedestrianCenter = Convert::MetersToFixed(pedestrian->mTransform.GetPosition2());
        glm::ivec2 pedestrianPoints[5];
        GetBoxPoints(pedestrianCenter, 0, pedestrianHalfSize, pedestrianHalfSize, pedestrianPoints);
        for (int ipoint = 0; ipoint < 5; ++ipoint)
        {
            if (IsPointInBox(pedestrianPoints[ipoint], position, mDirection, halfLength, halfWidth) ||
                IsPointInBox(points[ipoint], pedestrianCenter, 0, pedestrianHalfSize, pedestrianHalfSize))
            {
                return pedestrian;
            }
        }
    }
    return nullptr;
}

void Obstacle::UpdateSprite()
{
    // frames 1-5 roll, frame 6 lies, frames 8-12 sink
    int frame = -1;
    if ((mState >= 1) && (mState <= 8))
    {
        frame = mState - 1;
    }
    else if ((mState >= 9) && (mState <= 26))
    {
        frame = ((mState - 9) % 6) + 1;
    }
    else if ((mState >= 27) && (mState <= 31))
    {
        frame = mState - 19;
    }

    if (frame >= 0)
    {
        SetSprite(mGameObjectDesc->mBaseSprite + frame, 0);
    }
}

void Obstacle::StartSinking()
{
    mState = 26;
    UpdateSprite();
    mTickCounter = 0;
    mRotation = 0x100;
}

void Obstacle::SyncTransform()
{
    glm::vec3 position(Convert::FixedToMeters(mPosition.x), ZToHeight(mPositionZ), Convert::FixedToMeters(mPosition.y));
    SetTransform(position, -Convert::Fix16ToAngle((unsigned short) mRotation));
}

int Obstacle::GetObjectType() const
{
    return mGameObjectDesc->mObjectType;
}

int Obstacle::GetSpeed() const
{
    return mSpeed;
}

bool Obstacle::IsSolid() const
{
    return (mGameObjectDesc->mWeight == 3);
}

bool Obstacle::IsMoving() const
{
    return mIsMoving;
}
