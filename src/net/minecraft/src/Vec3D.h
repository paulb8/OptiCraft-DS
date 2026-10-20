#pragma once

#include "java/Type.h"
#include "java/String.h"

// net.minecraft.src.Vec3D
class Vec3D
{
public:
	static Vec3D *createVectorHelper(double d, double d1, double d2);
	static void initialize();                                       // reset per-frame pool index
	static void trimVectorPool(); // release temporary overflow heap memory
	static void resetVectorPool() { initialize(); } // reset pool
	static Vec3D *createVector(double d, double d1, double d2);

	// Hands back, when it goes out of scope, every pooled vector created since
	// it was made. For work whose vectors are scratch and none of which is
	// kept: a line-of-sight test, one sample of an explosion's reach. Java
	// left those to the garbage collector; here they would otherwise all stay
	// taken until the end of the tick, and an explosion makes thousands (past
	// the pool, each one a heap block).
	struct Scratch
	{
		Scratch() : mark(nextVector) {}
		~Scratch() { nextVector = mark; }
		Scratch(const Scratch &) = delete;
		Scratch &operator=(const Scratch &) = delete;
	private:
		int_t mark;
	};

private:
	Vec3D() = default;              // pool array construction
	Vec3D(double d, double d1, double d2);
	Vec3D *setComponents(double d, double d1, double d2);

public:
	Vec3D *subtract(Vec3D *vec3d);
	Vec3D *normalize();
	Vec3D *crossProduct(Vec3D *vec3d);
	double dotProduct(Vec3D *vec3d);
	Vec3D *addVector(double d, double d1, double d2);
	double distanceTo(Vec3D *vec3d);
	double squareDistanceTo(Vec3D *vec3d);
	double squareDistanceTo(double d, double d1, double d2);
	double lengthVector();
	Vec3D *getIntermediateWithXValue(Vec3D *vec3d, double d);
	Vec3D *getIntermediateWithYValue(Vec3D *vec3d, double d);
	Vec3D *getIntermediateWithZValue(Vec3D *vec3d, double d);
	jstring toString();
	void rotateAroundX(float f);
	void rotateAroundY(float f);

private:
	// 24 bytes a vector. Not shrunk for the DS the way AxisAlignedBB's pool is:
	// a fresh world peaks at 85 in use, but a village in a world brought over
	// from a PC reached 744 (the "memtrend" log line reports the peak).
	static constexpr int_t POOL_SIZE = 1024;
	static Vec3D pool[POOL_SIZE];
	static int_t nextVector;

public:
	static int_t peakVectors; // most ever handed out between two resets
	double xCoord;
	double yCoord;
	double zCoord;
};
