#pragma once
#include "CoreMinimal.h"

// Deterministic centimetre-scale field shared by the authority, clients and workers.
namespace StudyProceduralMine
{
	inline constexpr float ChunkSize = 200.f;
	inline constexpr float SampleSpacing = 12.5f;
	inline constexpr double RockThickness = 350.0;
	inline constexpr double TargetVoidVolumeCm3 = 5000.0 * 1000000.0;
	inline const FVector2D EntryElevatorCenter(0.0, 0.0);
	inline constexpr double ElevatorGoldExclusionRadiusCm = 200.0;
	// Increase the previous deposit density by 40%, preserving profile sizes.
	inline constexpr double GoldPocketSpacing = 180.0;
	inline constexpr float GoldPocketChance = .65f * .70f * 1.40f;
	struct FGoldPocketProfile
	{
		int32 Weight, MinSurface, MaxSurface;
		float MinWidth, MaxWidth, MinSpread, MaxSpread;
		float MinRootDepth, MaxRootDepth, MinTotalDepth, MaxTotalDepth;
		float MinCoreWidth, MaxCoreWidth;
		bool bBranches;
	};
	// The visible width/count and the buried depth are intentionally independent.
	// Width values are radii; depth values are measured inward from the initial wall.
	inline constexpr FGoldPocketProfile GoldPocketProfiles[] =
	{
		// Weight, visible count, width, spread, shallow root, total depth, core width, branching
		{30, 1, 2, 6.f, 10.f, 5.f, 11.f, 12.f, 22.f, 0.f, 0.f, 0.f, 0.f, false}, // small shallow
		{25, 2, 3, 22.f, 32.f, 15.f, 27.f, 8.f, 14.f, 0.f, 0.f, 0.f, 0.f, false}, // broad thin sheet
		{10, 3, 4, 8.f, 14.f, 24.f, 36.f, 12.f, 23.f, 0.f, 0.f, 0.f, 0.f, false},  // scattered shallow
		{19, 2, 3, 13.f, 20.f, 10.f, 21.f, 16.f, 24.f, 36.f, 52.f, 15.f, 22.f, false}, // medium
		{10, 1, 1, 6.f, 9.f, 4.f, 8.f, 13.f, 20.f, 58.f, 78.f, 19.f, 27.f, false}, // small mouth, deep core
		{4, 2, 3, 22.f, 30.f, 15.f, 25.f, 18.f, 25.f, 64.f, 85.f, 22.f, 30.f, false}, // broad rich
		{2, 1, 2, 7.f, 10.f, 6.f, 10.f, 16.f, 24.f, 80.f, 105.f, 18.f, 26.f, true}, // hidden branching rich
	};

	inline const FGoldPocketProfile& SelectGoldPocketProfile(FRandomStream& Random)
	{
		int32 Roll = Random.RandRange(0, 99);
		for (const FGoldPocketProfile& Profile : GoldPocketProfiles)
		{
			if (Roll < Profile.Weight) { return Profile; }
			Roll -= Profile.Weight;
		}
		return GoldPocketProfiles[0];
	}
	struct FGoldNugget
	{
		FVector Anchor, Normal, Tangent, Center;
		double Width, Height, OreWidth, OreDepth;
		int32 Seed;
		bool bBuried = false;
		FVector PocketAnchor = FVector::ZeroVector;
		FVector Bitangent = FVector::ZeroVector;

		double FrontDepth() const
		{
			return bBuried ? OreDepth : FMath::Max(OreDepth, FVector::DotProduct(Anchor - Center, Normal) + Height);
		}
		double BoundRadius() const
		{
			return FMath::Sqrt(FMath::Square(OreWidth * 1.25) + FMath::Square(FMath::Max(OreDepth, FrontDepth())));
		}
		// Fixed beveled hexagonal mineral body. Its planes never follow the
		// excavated surface; the only subsequent modification is a cut.
		double Distance(const FVector& P) const
		{
			const FVector D = P - Center;
			const double Along = FVector::DotProduct(D, Normal);
			const double X = FVector::DotProduct(D, Tangent) / OreWidth;
			const double Y = FVector::DotProduct(D, Bitangent) / OreWidth;
			const double Z = FMath::Abs(Along) / (Along >= 0.0 ? FrontDepth() : OreDepth);
			const double R = FMath::Max3(FMath::Abs(X), FMath::Abs(.5 * X + .8660254 * Y), FMath::Abs(-.5 * X + .8660254 * Y));
			return (FMath::Max3(R, Z, .82 * R + .58 * Z) - 1.0) * FMath::Min(OreWidth, OreDepth);
		}
		bool Contains(const FVector& P) const { return Distance(P) < 0.0; }
	};
	inline double SmoothMax(double A, double B, double K)
	{
		const double H = FMath::Clamp(0.5 + 0.5 * (A - B) / K, 0.0, 1.0);
		return FMath::Lerp(B, A, H) + K * H * (1.0 - H);
	}

	struct FLayout
	{
		struct FPassage
		{
			FVector2D A, D, Min, Max;
			double InvLengthSq, Radius;
			FPassage(FVector2D Start, FVector2D End, double R)
				: A(Start), D(End - Start), Min(FMath::Min(Start.X, End.X), FMath::Min(Start.Y, End.Y)),
				Max(FMath::Max(Start.X, End.X), FMath::Max(Start.Y, End.Y)),
				InvLengthSq(1.0 / FMath::Max(1.0, D.SizeSquared())), Radius(R) {}
			double Distance(const FVector2D& P, double Best) const
			{
				const double Bound = FMath::Max(FMath::Max(Min.X - P.X, P.X - Max.X), FMath::Max(Min.Y - P.Y, P.Y - Max.Y)) - Radius;
				if (Bound >= Best) { return Best; }
				const double T = FMath::Clamp(FVector2D::DotProduct(P - A, D) * InvLengthSq, 0.0, 1.0);
				return FMath::Min(Best, (P - A - D * T).Size() - Radius);
			}
		};
		TArray<FPassage, TInlineAllocator<80>> Passages;
		FVector2D Extent = FVector2D::ZeroVector;
		FVector NoiseOffset, MineralOffset;
		double HorizontalScale;
		int32 MineralSeed;

		explicit FLayout(int32 Seed, double Scale = 1.0) : HorizontalScale(Scale), MineralSeed(Seed)
		{
			FRandomStream Random(Seed);
			constexpr int32 Width = 4, Count = Width * Width, Entry = 5;
			const double Angle = Random.FRandRange(0.f, 2.f * PI);
			const FVector2D Axis(FMath::Cos(Angle), FMath::Sin(Angle));
			const FVector2D Across(-Axis.Y, Axis.X);
			FVector2D Nodes[Count];
			int32 Parent[Count];
			const auto Add = [&](FVector2D A, FVector2D B, double R)
			{
				A *= Scale; B *= Scale; R *= Scale;
				Passages.Emplace(A, B, R);
				Extent.X = FMath::Max(Extent.X, FMath::Max(FMath::Abs(A.X), FMath::Abs(B.X)) + R);
				Extent.Y = FMath::Max(Extent.Y, FMath::Max(FMath::Abs(A.Y), FMath::Abs(B.Y)) + R);
			};
			for (int32 I = 0; I < Count; ++I)
			{
				Parent[I] = I;
				const double X = (I % Width - 1) * 650.0 + Random.FRandRange(-125.f, 125.f);
				const double Y = (I / Width - 1) * 650.0 + Random.FRandRange(-125.f, 125.f);
				Nodes[I] = I == Entry ? FVector2D::ZeroVector : Axis * X + Across * Y;
				Add(Nodes[I], Nodes[I], I == Entry ? 260.0 : Random.FRandRange(180.f, 305.f));
			}
			struct FEdge { int32 A, B; float Weight; };
			TArray<FEdge, TInlineAllocator<24>> Edges;
			for (int32 I = 0; I < Count; ++I)
			{
				if (I % Width < Width - 1) { Edges.Add({I, I + 1, Random.FRand()}); }
				if (I / Width < Width - 1) { Edges.Add({I, I + Width, Random.FRand()}); }
			}
			Edges.Sort([](const FEdge& A, const FEdge& B) { return A.Weight < B.Weight; });
			const auto Root = [&](int32 I) { while (Parent[I] != I) { I = Parent[I]; } return I; };
			const auto Connect = [&](const FEdge& E)
			{
				const FVector2D A = Nodes[E.A], B = Nodes[E.B];
				const FVector2D D = (B - A).GetSafeNormal();
				const FVector2D Bend = (A + B) * .5 + FVector2D(-D.Y, D.X) * Random.FRandRange(-130.f, 130.f);
				const double R = Random.FRandRange(125.f, 185.f);
				Add(A, Bend, R); Add(Bend, B, R);
			};
			TArray<FEdge, TInlineAllocator<9>> Loops;
			for (const FEdge& E : Edges)
			{
				const int32 A = Root(E.A), B = Root(E.B);
				if (A != B) { Parent[A] = B; Connect(E); }
				else { Loops.Add(E); }
			}
			// A connected backbone plus several independent loops; rock islands remain between passages.
			const int32 LoopCount = Random.RandRange(4, 7);
			for (int32 I = 0; I < FMath::Min(LoopCount, Loops.Num()); ++I) { Connect(Loops[I]); }
			NoiseOffset = FVector(Random.FRandRange(-75.f, 75.f), Random.FRandRange(-75.f, 75.f), Random.FRandRange(-75.f, 75.f));
			MineralOffset = FVector(Random.FRandRange(-75.f, 75.f), Random.FRandRange(-75.f, 75.f), Random.FRandRange(-75.f, 75.f));
		}

		double PlanarDistance(const FVector2D& XY) const
		{
			double Best = TNumericLimits<double>::Max();
			for (const FPassage& P : Passages) { Best = P.Distance(XY, Best); }
			return Best;
		}
		double EstimateFootprintArea() const
		{
			constexpr double Step = 60.0;
			int32 Count = 0;
			for (double Y = -Extent.Y; Y <= Extent.Y; Y += Step)
			for (double X = -Extent.X; X <= Extent.X; X += Step)
				if (PlanarDistance({X,Y}) < 0.0) { ++Count; }
			return Count * Step * Step;
		}
		double RawElevation(const FVector2D& XY) const
		{
			const FVector2D Offset(NoiseOffset.X, NoiseOffset.Y);
			const double Broad = FMath::PerlinNoise2D(XY * .0015 + Offset) - FMath::PerlinNoise2D(Offset);
			const double Detail = FMath::PerlinNoise2D(XY * .0038 + Offset * .7) - FMath::PerlinNoise2D(Offset * .7);
			return (205.0 * Broad + 95.0 * Detail) * FMath::SmoothStep(220.0, 500.0, XY.Size());
		}
		double FloorHeight(const FVector2D& XY) const
		{
			// Wide horizontal shelves with short, steep eroded risers (not ramps).
			constexpr double Step = 55.0;
			const double Level = RawElevation(XY) / Step + .5;
			const double Base = FMath::FloorToDouble(Level);
			const double Terrace = (Base + FMath::SmoothStep(.84, 1.0, Level - Base)) * Step;
			const FVector2D Offset(NoiseOffset.X, NoiseOffset.Y);
			return Terrace + 6.0 * FMath::PerlinNoise2D(XY * .012 + Offset) * FMath::SmoothStep(100.0, 250.0, XY.Size());
		}
		struct FColumn { double Side, Floor, CeilingBase; };
		FColumn MakeColumn(const FVector2D& XY) const
		{
			const double Floor = FloorHeight(XY);
			const double Ceiling = FMath::Max(Floor + 270.0, RawElevation(XY) + 310.0);
			return {PlanarDistance(XY), Floor, Ceiling};
		}
		double CaveDistance(const FVector& P, const FColumn& Column) const
		{
			const double Broad = FMath::PerlinNoise3D(P * .006 + NoiseOffset);
			const double Strata = FMath::PerlinNoise3D(FVector(P.X * .008, P.Y * .008, P.Z * .045) + NoiseOffset);
			return SmoothMax(Column.Side + 46.0 * Broad + 19.0 * Strata,
				FMath::Max(Column.Floor - P.Z, P.Z - Column.CeilingBase - 20.0 * Strata), 28.0);
		}
		double CaveDistance(const FVector& P) const { return CaveDistance(P, MakeColumn({P.X,P.Y})); }
		double EstimateVoidVolume() const
		{
			constexpr double XYStep = 75.0, ZStep = 35.0;
			int64 Count = 0;
			for (double Y = -Extent.Y - 100; Y <= Extent.Y + 100; Y += XYStep)
			for (double X = -Extent.X - 100; X <= Extent.X + 100; X += XYStep)
			{
				const FColumn C = MakeColumn({X,Y});
				if (C.Side > 65.0) { continue; }
				for (double Z = C.Floor + ZStep * .5; Z < C.CeilingBase + 20.0; Z += ZStep)
					if (CaveDistance({X,Y,Z}, C) < 0.0) { ++Count; }
			}
			return Count * XYStep * XYStep * ZStep;
		}
		// Project a deterministic candidate onto the original inner cave surface.
		// No excavation state enters this step: the gold reserves never regenerate.
		bool ProjectGoldSurface(FVector& P, FVector& OutNormal, double MaxTravel) const
		{
			const FVector Start = P;
			for (int32 I = 0; I < 6; ++I)
			{
				const FColumn Column = MakeColumn({P.X, P.Y});
				const double D = CaveDistance(P, Column);
				if (FMath::Abs(D) > MaxTravel + 20.0) { return false; }
				const FVector G((CaveDistance(P + FVector(4,0,0)) - CaveDistance(P - FVector(4,0,0))) / 8.0,
					(CaveDistance(P + FVector(0,4,0)) - CaveDistance(P - FVector(0,4,0))) / 8.0,
					(CaveDistance(P + FVector(0,0,4), Column) - CaveDistance(P - FVector(0,0,4), Column)) / 8.0);
				const double Len = G.Size();
				if (Len < .08) { return false; }
				OutNormal = -G / Len;
				if (FMath::Abs(D) <= 1.5) { return true; }
				P += OutNormal * FMath::Clamp(D / Len, -30.0, 30.0);
				if (FVector::DistSquared(P, Start) > FMath::Square(MaxTravel)) { return false; }
			}
			return false;
		}

		// A chunk owns the entire deposit if it contains its projected pocket anchor.
		void CollectOwnedGoldNuggets(const FTransform& ChunkToWorld, const FVector& Origin,
			double HalfSize, TArray<FGoldNugget>& Out) const
		{
			Out.Reset();
			const FVector Shift = MineralOffset * 2.0;
			constexpr double MaxAnchorOffset = 60.0;
			const FBox Search = FBox(FVector(-HalfSize), FVector(HalfSize))
				.TransformBy(ChunkToWorld).ShiftBy(-Origin).ExpandBy(MaxAnchorOffset);
			const auto Key = [&](const FVector& P)
			{
				const FVector Q = (P + Shift) / GoldPocketSpacing;
				return FIntVector(FMath::FloorToInt(Q.X), FMath::FloorToInt(Q.Y), FMath::FloorToInt(Q.Z));
			};
			const FIntVector Lo = Key(Search.Min), Hi = Key(Search.Max);
			for (int32 Z = Lo.Z; Z <= Hi.Z; ++Z)
			for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
			for (int32 X = Lo.X; X <= Hi.X; ++X)
			{
				const FIntVector Region(X,Y,Z);
				const FVector CellCenter = (FVector(Region) + FVector(.5)) * GoldPocketSpacing - Shift;
				if (!Search.IsInsideOrOn(CellCenter)) { continue; }
				FRandomStream Random(static_cast<int32>(HashCombineFast(GetTypeHash(Region), GetTypeHash(MineralSeed))));
				if (Random.FRand() >= GoldPocketChance) { continue; }
				FVector Pocket = CellCenter + FVector(Random.FRandRange(-18.f,18.f), Random.FRandRange(-18.f,18.f), Random.FRandRange(-18.f,18.f));
				if (FMath::Abs(CaveDistance(Pocket)) > 75.0) { continue; }
				FVector N;
				if (!ProjectGoldSurface(Pocket, N, 70.0)) { continue; }
				if ((FVector2D(Pocket) - EntryElevatorCenter).SizeSquared() <= FMath::Square(ElevatorGoldExclusionRadiusCm)) { continue; }
				// Keep clusters well inside their own region so adjacent deposits
				// cannot merge into one effectively endless seam.
				if ((Pocket - CellCenter).GetAbsMax() > MaxAnchorOffset) { continue; }
				const FVector AnchorInChunk = ChunkToWorld.InverseTransformPosition(Pocket + Origin);
				if (AnchorInChunk.GetMin() < -HalfSize || AnchorInChunk.GetMax() >= HalfSize) { continue; }

				const FGoldPocketProfile& Profile = SelectGoldPocketProfile(Random);
				const FVector T = FVector::CrossProduct(FMath::Abs(N.Z) < .9 ? FVector::UpVector : FVector::RightVector, N).GetSafeNormal();
				const FVector B = FVector::CrossProduct(N, T);
				const int32 Count = Random.RandRange(Profile.MinSurface, Profile.MaxSurface);
				const double Rotation = Random.FRandRange(0.f, 2.f * PI);
				const double RootDepth = Random.FRandRange(Profile.MinRootDepth, Profile.MaxRootDepth);
				const auto Add = [&](FGoldNugget Nugget)
				{
					// Reject the whole body if any part can reach the elevator's vertical clearance.
					const double Radius = Nugget.BoundRadius();
					if ((FVector2D(Nugget.Center) - EntryElevatorCenter).SizeSquared() <= FMath::Square(ElevatorGoldExclusionRadiusCm + Radius)) { return; }
					Nugget.PocketAnchor = Pocket;
					FRandomStream Shape(Nugget.Seed);
					const double A = Shape.FRandRange(0.f, 2.f * PI);
					const FVector Across = FVector::CrossProduct(Nugget.Normal, Nugget.Tangent);
					Nugget.Tangent = Nugget.Tangent * FMath::Cos(A) + Across * FMath::Sin(A);
					Nugget.Bitangent = FVector::CrossProduct(Nugget.Normal, Nugget.Tangent);
					Out.Add(Nugget);
				};
				FVector Mouth = Pocket, MouthNormal = N;
				bool bHasMouth = false;
				for (int32 K = 0; K < Count; ++K)
				{
					const double A = Rotation + K * 2.0 * PI / Count;
					const double Spread = K == 0 ? 0.0 : Random.FRandRange(Profile.MinSpread, Profile.MaxSpread);
					FVector Anchor = Pocket + (T * FMath::Cos(A) + B * FMath::Sin(A)) * Spread;
					FVector Normal;
					if (!ProjectGoldSurface(Anchor, Normal, 19.0) || FVector::DotProduct(N,Normal) < .45)
					{
						// Keep at least one exposed nugget even on a sharp terrace
						// where the wider offsets cannot be projected onto the wall.
						if (bHasMouth) { continue; }
						Anchor = Pocket;
						Normal = N;
					}
					if (!bHasMouth) { Mouth = Anchor; MouthNormal = Normal; bHasMouth = true; }
					const FVector Tangent = FVector::CrossProduct(FMath::Abs(Normal.Z) < .9 ? FVector::UpVector : FVector::RightVector, Normal).GetSafeNormal();
					const double Width = Random.FRandRange(Profile.MinWidth, Profile.MaxWidth);
					const double Height = FMath::Clamp(Width * Random.FRandRange(.35f,.65f), 5.0, 17.0);
					const int32 ShapeSeed = Random.RandRange(0, MAX_int32 - 1);
					const double Depth = RootDepth * Random.FRandRange(.85f,1.f);
					Add({Anchor, Normal, Tangent, Anchor - Normal * (Depth * .30),
						Width, Height, Width + 3.0, Depth * .70, ShapeSeed});
				}
				if (!bHasMouth || Profile.MaxTotalDepth <= 0.f) { continue; }

				// Hidden cores start behind the visible mouth, overlapping the
				// shallow root a little. The deeper anchors are not drawn until the
				// actual dug surface intersects their mineral volume.
				const double TotalDepth = Random.FRandRange(Profile.MinTotalDepth, Profile.MaxTotalDepth);
				const FVector CoreT = FVector::CrossProduct(FMath::Abs(MouthNormal.Z) < .9 ? FVector::UpVector : FVector::RightVector, MouthNormal).GetSafeNormal();
				const FVector CoreB = FVector::CrossProduct(MouthNormal, CoreT);
				const double BendAngle = Random.FRandRange(0.f, 2.f * PI);
				const FVector Bend = CoreT * FMath::Cos(BendAngle) + CoreB * FMath::Sin(BendAngle);
				const auto AddCore = [&](double StartDepth, double EndDepth, const FVector& Lateral)
				{
					double Near = StartDepth;
					while (Near < EndDepth - 4.0)
					{
						const double Far = FMath::Min(EndDepth, Near + Random.FRandRange(22.f,32.f));
						const double Mid = (Near + Far) * .5, DepthRadius = (Far - Near) * .5;
						const FVector Center = Mouth - MouthNormal * Mid + Lateral * FMath::Clamp((Mid - StartDepth) / FMath::Max(1.0, EndDepth - StartDepth), 0.0, 1.0);
						const double OreWidth = Random.FRandRange(Profile.MinCoreWidth, Profile.MaxCoreWidth);
						const double Width = OreWidth * .92;
						const double Height = FMath::Clamp(Width * Random.FRandRange(.38f,.62f), 7.0, 17.0);
						const int32 ShapeSeed = Random.RandRange(0, MAX_int32 - 1);
						// The ore is only recovered in solid rock; stop a lobe from
						// extending through the finite shell into exterior empty space.
						const double D = CaveDistance(Center);
						if (D > 0.0 && D < RockThickness)
						{
							Add({Center + MouthNormal * (DepthRadius * .55), MouthNormal, CoreT, Center,
								Width, Height, OreWidth, DepthRadius, ShapeSeed, true});
						}
						if (Far >= EndDepth) { break; }
						Near = Far - 6.0; // overlap adjacent lobes, never count a sample twice
					}
				};
				AddCore(RootDepth * .55, TotalDepth, Bend * Random.FRandRange(6.f,18.f));
				if (Profile.bBranches)
				{
					// A second finite branch diverges inside the rock, not at the mouth.
					AddCore(TotalDepth * .40, TotalDepth * .90, -Bend * Random.FRandRange(18.f,32.f));
				}
			}
		}
		double RockDistance(const FVector& P, const FColumn& C) const
		{
			const double D = CaveDistance(P, C);
			return FMath::Max(-D, D - RockThickness);
		}
		double RockDistance(const FVector& P) const { return RockDistance(P, MakeColumn({P.X,P.Y})); }
		// Conservative interval of the field for a fixed XY column, including all noise.
		void ColumnRange(const FColumn& C, double LowZ, double HighZ, double& Low, double& High) const
		{
			const double Mid = FMath::Clamp((C.Floor + C.CeilingBase + 20.0) * .5, LowZ, HighZ);
			Low = SmoothMax(C.Side - 65.0, FMath::Max(C.Floor - Mid, Mid - C.CeilingBase - 20.0), 28.0);
			High = SmoothMax(C.Side + 65.0, FMath::Max(C.Floor - LowZ, HighZ - C.CeilingBase + 20.0), 28.0);
		}
		bool ChunkHasRock(const FVector& Center) const
		{
			if (RockDistance(Center) <= 0.0) { return true; }
			constexpr int32 Cells = int32(ChunkSize / SampleSpacing);
			for (int32 Y = 0; Y <= Cells; ++Y)
			for (int32 X = 0; X <= Cells; ++X)
			{
				FVector P = Center + FVector(X,Y,0) * SampleSpacing - FVector(ChunkSize * .5);
				const FColumn C = MakeColumn({P.X,P.Y});
				double Low, High; ColumnRange(C, P.Z, P.Z + ChunkSize, Low, High);
				if (High < 0.0 || Low > RockThickness) { continue; }
				if (Low > 0.0 && High < RockThickness) { return true; }
				for (int32 Z = 0; Z <= Cells; ++Z, P.Z += SampleSpacing)
					if (RockDistance(P, C) <= 0.0) { return true; }
			}
			return false;
		}
		// Only the accessible inner surface needs an initial mesh. Exterior and solid rock are implicit.
		void MakeChunkColumns(const FVector2D& Center, TArray<FColumn>& Columns) const
		{
			constexpr int32 N = int32(ChunkSize / SampleSpacing) + 1;
			Columns.Reset(N * N);
			for (int32 Y = 0; Y < N; ++Y)
			for (int32 X = 0; X < N; ++X)
				Columns.Add(MakeColumn(Center + FVector2D(X, Y) * SampleSpacing - FVector2D(ChunkSize * .5, ChunkSize * .5)));
		}
		bool ChunkHasInnerSurface(const FVector& Center, TConstArrayView<FColumn> Columns) const
		{
			constexpr int32 Cells = int32(ChunkSize / SampleSpacing);
			bool bAir = false, bRock = false;
			for (int32 Y = 0; Y <= Cells; Y += Cells / 2)
			for (int32 X = 0; X <= Cells; X += Cells / 2)
			{
				FVector P = Center + FVector(X,Y,0) * SampleSpacing - FVector(ChunkSize * .5);
				const FColumn& C = Columns[Y * (Cells + 1) + X];
				for (int32 Z = 0; Z <= Cells; Z += Cells / 2, P.Z += ChunkSize * .5)
				{
					if (CaveDistance(P,C) < 0.0) { bAir = true; } else { bRock = true; }
					if (bAir && bRock) { return true; }
				}
			}
			for (int32 Y = 0; Y <= Cells; ++Y)
			for (int32 X = 0; X <= Cells; ++X)
			{
				FVector P = Center + FVector(X,Y,0) * SampleSpacing - FVector(ChunkSize * .5);
				const FColumn& C = Columns[Y * (Cells + 1) + X];
				double Low, High; ColumnRange(C,P.Z,P.Z+ChunkSize,Low,High);
				if (High < 0.0) { bAir = true; }
				else if (Low > 0.0) { bRock = true; }
				else for (int32 Z = 0; Z <= Cells; ++Z, P.Z += SampleSpacing)
				{
					if (CaveDistance(P,C) < 0.0) { bAir = true; } else { bRock = true; }
					if (bAir && bRock) { return true; }
				}
				if (bAir && bRock) { return true; }
			}
			return false;
		}
	};
}
