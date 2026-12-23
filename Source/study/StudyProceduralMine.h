#pragma once
#include "CoreMinimal.h"

// Deterministic centimetre-scale field shared by the authority, clients and workers.
namespace StudyProceduralMine
{
	inline constexpr float ChunkSize = 200.f;
	inline constexpr float SampleSpacing = 12.5f;
	inline constexpr double RockThickness = 350.0;
	inline constexpr double TargetVoidVolumeCm3 = 5000.0 * 1000000.0;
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
		double GoldField(const FVector& P) const
		{
			// Keep roughly 30% of spatial vein regions. The same deterministic mask
			// drives both exposed crystals and recovered ore, without changing the
			// appearance or grade of the veins that remain.
			const FVector Q = (P + MineralOffset * 2.0) / 180.0;
			const FIntVector Region(FMath::FloorToInt(Q.X), FMath::FloorToInt(Q.Y), FMath::FloorToInt(Q.Z));
			const FRandomStream RegionRandom(static_cast<int32>(HashCombineFast(GetTypeHash(Region), GetTypeHash(MineralSeed))));
			if (RegionRandom.FRand() >= .30f) { return -1.0; }
			const double Noise = FMath::PerlinNoise3D(FVector(P.X * .005 + 32.7, P.Y * .005 - 17.4, P.Z * .018 + 8.1) + MineralOffset);
			const double Detail = FMath::PerlinNoise3D(P * .025 + FVector(19.3, 6.2, -21.0) + MineralOffset);
			const double Mask = Noise + .23 * Detail - .39;
			return Mask <= 0.0 ? Mask : FMath::Min(Mask, (140.0 - CaveDistance(P)) / 140.0);
		}
		bool HasGold(const FVector& P) const { return GoldField(P) > 0.0; }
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
