#include "Spinner.h"
#include "Engine.h"
#include "Log.h"

// Spins its node around the up axis.

DEFINE_NODE(Spinner, Node3D);

void Spinner::Start()
{
    Node3D::Start();
    mSpeed = 90.0f;
    mElapsed = 0.0f;
    LogDebug("Spinner started on %s", GetName().c_str());
}

void Spinner::Tick(float deltaTime)
{
    Node3D::Tick(deltaTime);

    mElapsed += deltaTime;
    if (mElapsed > MAX_SPIN_TIME)
    {
        mSpeed = 0.0f;
        return;
    }

    glm::vec3 rotation = GetRotationEuler();
    rotation.y += mSpeed * deltaTime;
    SetRotation(rotation);

    for (int i = 0; i < GetNumChildren(); ++i)
    {
        Node* child = GetChild(i);
        child->SetVisible(mSpeed > 0.0f);
    }
}

float Spinner::GetSpeed() const
{
    return mSpeed;
}
