#include "StudyMineMinimap.h"
#include "MineGenerator.h"
#include "DigVolume.h"
#include "StudyProceduralMine.h"
#include "Widgets/SLeafWidget.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

namespace
{
	constexpr double CellCm = 80.0;
	constexpr double PixelsPerCm = .085;
	constexpr int32 CellRange = 17;
	const FLinearColor Outline(.13f, .66f, .62f, .85f);
	const FLinearColor Gold(1.f, .67f, .18f, 1.f);
	const FLinearColor GuideColor(.66f, .87f, 1.f, 1.f);
	struct FMapCell
	{
		float Floor = 0.f;
		bool bOpen = false;
	};
}

class SStudyMineMinimap final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SStudyMineMinimap) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&) {}

	void Update(const AMineGenerator& Mine, const FVector& Position, float Yaw)
	{
		if (!Layout.IsSet() || Seed != Mine.ProceduralSeed || Scale != Mine.ProceduralScale || Origin != Mine.GetActorLocation())
		{
			Seed = Mine.ProceduralSeed;
			Scale = Mine.ProceduralScale;
			Origin = Mine.GetActorLocation();
			Layout.Emplace(Seed, Scale);
			Cells.Reset();
			Holes.Reset();
			NextHoleScan = 0.0;
		}
		Player = Position - Origin;
		Heading = Yaw;
		const FIntPoint NextCenter(FMath::FloorToInt(Player.X / CellCm), FMath::FloorToInt(Player.Y / CellCm));
		if (Cells.IsEmpty() || NextCenter != Center)
		{
			Center = NextCenter;
			for (int32 X = Center.X - CellRange - 1; X <= Center.X + CellRange + 1; ++X)
			for (int32 Y = Center.Y - CellRange - 1; Y <= Center.Y + CellRange + 1; ++Y)
			{
				const FIntPoint Key(X, Y);
				if (Cells.Contains(Key)) { continue; }
				const FVector2D XY((X + .5) * CellCm, (Y + .5) * CellCm);
				const auto Column = Layout->MakeColumn(XY);
				const bool bOpen = Column.Side < 50.0 && Layout->CaveDistance(FVector(XY, Column.Floor + 115.0), Column) < 0.0;
				Cells.Add(Key, {float(Column.Floor), bOpen});
			}
			// Keep only the current neighborhood plus a small cache margin.
			for (auto It = Cells.CreateIterator(); It; ++It)
			{
				if (FMath::Abs(It.Key().X - Center.X) > CellRange + 8 || FMath::Abs(It.Key().Y - Center.Y) > CellRange + 8) { It.RemoveCurrent(); }
			}
		}
		const double Now = FPlatformTime::Seconds();
		if (Now >= NextHoleScan)
		{
			NextHoleScan = Now + .25;
			Holes.Reset();
			TArray<ADigVolume*> Nearby;
			ADigVolume::QueryContinuousChunks(Mine.GetWorld(), FBox(Position - FVector(1500,1500,400), Position + FVector(1500,1500,400)), Nearby);
			TSet<FIntVector> Seen;
			for (const ADigVolume* Chunk : Nearby)
			{
				if (!IsValid(Chunk) || Chunk->ProceduralSeed != Seed || !Chunk->GeneratorOrigin.Equals(Origin)) { continue; }
				for (const FDigHole& Hole : Chunk->DigHoles)
				{
					const FVector Local = Chunk->GetActorTransform().TransformPosition(Hole.Center) - Origin;
					if (FMath::Abs(Local.Z - Player.Z) > 200 || FVector2D(Local - Player).SizeSquared() > FMath::Square(1500.0)) { continue; }
					const FIntVector Key(FMath::RoundToInt(Local.X), FMath::RoundToInt(Local.Y), FMath::RoundToInt(Local.Z));
					if (Seen.Contains(Key)) { continue; }
					Seen.Add(Key);
					Holes.Emplace(Local, Hole.RadiusCm);
				}
			}
		}
		Invalidate(EInvalidateWidgetReason::Paint);
	}

private:
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(252, 228); }

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geo, const FSlateRect&, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
	{
		const FVector2D Size = Geo.GetLocalSize();
		const FVector2D Mid(Size.X * .5, Size.Y * .5);
		const FVector2D PlotMin(9, 30), PlotMax(Size.X - 9, Size.Y - 30);
		const auto Project = [&](const FVector& P) { return Mid + FVector2D((P.Y - Player.Y) * PixelsPerCm, -(P.X - Player.X) * PixelsPerCm); };
		const auto Inside = [&](FVector2D P, double Margin = 0.) { return P.X >= PlotMin.X + Margin && P.X <= PlotMax.X - Margin && P.Y >= PlotMin.Y + Margin && P.Y <= PlotMax.Y - Margin; };
		const auto Box = [&](int32 Z, FVector2D P, FVector2D S, FLinearColor C)
		{
			FSlateDrawElement::MakeBox(Out, Layer + Z, Geo.ToPaintGeometry(FVector2f(S), FSlateLayoutTransform(FVector2f(P))),
				FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None, C);
		};
		const auto Line = [&](int32 Z, TArray<FVector2f> Points, FLinearColor C, float Width = 1.f)
		{
			FSlateDrawElement::MakeLines(Out, Layer + Z, Geo.ToPaintGeometry(), MoveTemp(Points), ESlateDrawEffect::None, C, true, Width);
		};
		const auto Label = [&](int32 Z, FVector2D P, const TCHAR* Text, FLinearColor C, int32 Font = 10)
		{
			FSlateDrawElement::MakeText(Out, Layer + Z, Geo.ToPaintGeometry(FVector2f(100, 20), FSlateLayoutTransform(FVector2f(P))),
				FText::FromString(Text), FCoreStyle::GetDefaultFontStyle("Regular", Font), ESlateDrawEffect::None, C);
		};
		Box(0, FVector2D::ZeroVector, Size, FLinearColor(.012f, .027f, .035f, .90f));
		Box(1, PlotMin, PlotMax - PlotMin, FLinearColor(.012f, .055f, .065f, .85f));
		Box(2, FVector2D(0,0), FVector2D(Size.X, 2), Outline);
		Label(8, FVector2D(10, 7), TEXT("CAVE SCANNER"), GuideColor, 12);
		Label(8, FVector2D(Size.X - 54, 8), TEXT("N +X"), Outline);
		// Cached SDF floor bands; the map never renders a second 3D scene.
		const double Half = CellCm * PixelsPerCm * .5;
		for (int32 X = Center.X - CellRange; X <= Center.X + CellRange; ++X)
		for (int32 Y = Center.Y - CellRange; Y <= Center.Y + CellRange; ++Y)
		{
			const FMapCell* C = Cells.Find(FIntPoint(X,Y));
			if (!C || !C->bOpen) { continue; }
			const FVector2D P = Project(FVector((X + .5)*CellCm, (Y + .5)*CellCm, C->Floor));
			if (!Inside(P, Half + 1)) { continue; }
			const float Height = FMath::Clamp((C->Floor + 180.f) / 360.f, 0.f, 1.f);
			const FLinearColor Fill = FMath::Lerp(FLinearColor(.025f,.18f,.20f,.84f), FLinearColor(.14f,.44f,.38f,.91f), Height);
			Box(3, P - FVector2D(Half,Half), FVector2D(Half*2+.25,Half*2+.25), Fill);
			const FIntPoint Neighbors[] = {{X,Y-1},{X,Y+1},{X+1,Y},{X-1,Y}};
			const FVector2D A[] = {{-Half,-Half},{Half,-Half},{-Half,-Half},{-Half,Half}};
			const FVector2D B[] = {{-Half,Half},{Half,Half},{Half,-Half},{Half,Half}};
			for (int32 I = 0; I < 4; ++I)
			{
				const FMapCell* N = Cells.Find(Neighbors[I]);
				if (!N || !N->bOpen || C->Floor - N->Floor > 40.f)
				{
					Line(4, {FVector2f(P + A[I]), FVector2f(P + B[I])}, Outline, N && N->bOpen ? .7f : 1.2f);
				}
			}
		}
		// Dig marks are a lightweight approximation of excavated cavities, not a second collision mesh.
		for (const TPair<FVector,float>& Hole : Holes)
		{
			const FVector2D P = Project(Hole.Key);
			const double R = FMath::Clamp(Hole.Value * PixelsPerCm, 1.0, 15.0);
			if (!Inside(P, R + 1)) { continue; }
			Box(5, P - FVector2D(R,R), FVector2D(R*2,R*2), FLinearColor(.17f,.56f,.52f,.65f));
		}
		const auto Service = [&](FVector Location, FLinearColor Color)
		{
			const FVector2D P = Project(Location);
			if (Inside(P, 5))
			{
				Line(6, {FVector2f(P+FVector2D(0,-4)),FVector2f(P+FVector2D(4,0)),FVector2f(P+FVector2D(0,4)),FVector2f(P+FVector2D(-4,0)),FVector2f(P+FVector2D(0,-4))}, Color, 1.8f);
			}
		};
		Service(AMineGenerator::ContinuousGuideOffset(), GuideColor);
		Service(AMineGenerator::ContinuousStashOffset(), Gold);
		const double Rad = FMath::DegreesToRadians(double(Heading));
		const FVector2D Fwd(FMath::Sin(Rad), -FMath::Cos(Rad)), Right(-Fwd.Y,Fwd.X);
		Line(7, {FVector2f(Mid+Fwd*8),FVector2f(Mid-Fwd*5+Right*4),FVector2f(Mid-Fwd*2),FVector2f(Mid-Fwd*5-Right*4),FVector2f(Mid+Fwd*8)}, FLinearColor::White, 2.f);
		Box(8, FVector2D(12, Size.Y-19), FVector2D(6,6), GuideColor);
		Label(8, FVector2D(23, Size.Y-24), TEXT("Guide"), GuideColor);
		Box(8, FVector2D(83, Size.Y-19), FVector2D(6,6), Gold);
		Label(8, FVector2D(94, Size.Y-24), TEXT("Stash"), Gold);
		Line(8, {FVector2f(Size.X-55,Size.Y-14),FVector2f(Size.X-55+5*100*PixelsPerCm,Size.Y-14)}, Outline, 2.f);
		Label(8, FVector2D(Size.X-53, Size.Y-29), TEXT("5 m"), Outline);
		return Layer + 8;
	}

	TOptional<StudyProceduralMine::FLayout> Layout;
	TMap<FIntPoint,FMapCell> Cells;
	TArray<TPair<FVector,float>> Holes;
	FIntPoint Center = FIntPoint::ZeroValue;
	FVector Origin = FVector::ZeroVector, Player = FVector::ZeroVector;
	int32 Seed = 0;
	float Scale = 0.f, Heading = 0.f;
	double NextHoleScan = 0.0;
};

TSharedRef<SWidget> UStudyMineMinimap::RebuildWidget()
{
	MapSlate = SNew(SStudyMineMinimap);
	return MapSlate.ToSharedRef();
}

void UStudyMineMinimap::ReleaseSlateResources(bool bReleaseChildren)
{
	Super::ReleaseSlateResources(bReleaseChildren);
	MapSlate.Reset();
}

void UStudyMineMinimap::UpdateMap(const AMineGenerator& Mine, const FVector& Player, float Yaw)
{
	if (MapSlate) { MapSlate->Update(Mine, Player, Yaw); }
}
