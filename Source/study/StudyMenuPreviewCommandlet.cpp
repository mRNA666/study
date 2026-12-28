#include "StudyMenuPreviewCommandlet.h"

#if WITH_EDITOR

#include "StudyMenuWidget.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Interfaces/ISlateRHIRendererModule.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "RenderingThread.h"
#include "RHITypes.h"
#include "TextureResource.h"
#include "Slate/WidgetRenderer.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	struct FMenuArtworkView
	{
		EStudyMenuPage Page;
		bool bFromMain;
		FIntPoint Size;
		const TCHAR* FileName;
	};

	bool RenderMenuArtwork(FWidgetRenderer& Renderer, const FMenuArtworkView& View, const FString& OutputDir)
	{
		// No CreateWidget(Player), AddToViewport, ShowPage, or ShowMainMenu.
		// The preview helper presents only transient UMG visuals.
		TStrongObjectPtr<UStudyMenuWidget> Widget(NewObject<UStudyMenuWidget>(GetTransientPackage(), NAME_None, RF_Transient));
		if (!Widget.IsValid() || !Widget->Initialize())
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Could not initialize native menu widget."));
			return false;
		}

		Widget->PrepareEditorPreview(View.Page, View.bFromMain);
		TSharedRef<SWidget> SlateWidget = Widget->TakeWidget();
		const FVector2D Size(View.Size.X, View.Size.Y);

		TStrongObjectPtr<UTextureRenderTarget2D> Target(Renderer.DrawWidget(SlateWidget, Size));
		if (!Target.IsValid())
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Render target creation failed."));
			return false;
		}
		FlushRenderingCommands();

		// A second static draw allows first-use font atlas entries and texture resources
		// to settle. It does not tick a world or exercise any gameplay/input handlers.
		Renderer.DrawWidget(Target.Get(), SlateWidget, Size, 0.f, false);
		FlushRenderingCommands();

		// Slate is already rendering display/gamma-encoded colors. The generic
		// ExportRenderTarget2DAsPNG path inferred linear from TargetGamma=1
		// and applied a second sRGB conversion, washing out the preview.
		FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
		FReadSurfaceDataFlags ReadFlags(RCM_UNorm);
		ReadFlags.SetLinearToGamma(false);
		TArray<FColor> Pixels;
		if (!Resource || !Resource->ReadPixels(Pixels, ReadFlags)
			|| Pixels.Num() != View.Size.X * View.Size.Y)
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] BGRA8 readback failed: %s"), View.FileName);
			return false;
		}
		// Preserve existing RGB/alpha bytes. Explicitly declare sRGB so the
		// PNG compressor cannot misinterpret the already encoded pixels.
		const FImageView Image(Pixels.GetData(), View.Size.X, View.Size.Y, EGammaSpace::sRGB);
		TArray64<uint8> Png;
		if (!FImageUtils::CompressImage(Png, TEXT("PNG"), Image) || Png.Num() <= 8)
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] PNG compression failed: %s"), View.FileName);
			return false;
		}
		const FString File = FPaths::Combine(OutputDir, View.FileName);
		if (!FFileHelper::SaveArrayToFile(Png, *File))
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Could not save %s"), *File);
			return false;
		}
		UE_LOG(LogTemp, Display, TEXT("[MenuArtwork] Exported %dx%d -> %s"), View.Size.X, View.Size.Y, *File);
		return true;
	}
}

UStudyMenuPreviewCommandlet::UStudyMenuPreviewCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
	ShowErrorCount = true;
}

int32 UStudyMenuPreviewCommandlet::Main(const FString& Params)
{
	const TCHAR* CommandLine = FCommandLine::Get();
	if (!IsRunningCommandlet() || !FApp::CanEverRender()
		|| !FParse::Param(CommandLine, TEXT("AllowCommandletRendering"))
		|| !FParse::Param(CommandLine, TEXT("RenderOffscreen"))
		|| !FParse::Param(CommandLine, TEXT("Unattended"))
		|| !FParse::Param(CommandLine, TEXT("NoSound"))
		|| FParse::Param(CommandLine, TEXT("NullRHI")))
	{
		UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Editor commandlet with -AllowCommandletRendering -RenderOffscreen -Unattended -NoSound and a real RHI is required."));
		return 1;
	}

	// Commandlets normally initialize neither Slate nor its renderer. Use the
	// existing engine renderer when available, or initialize it without windows.
	if (!FSlateApplication::IsInitialized())
	{
		FSlateApplication::Create();
	}
	if (!FSlateApplication::Get().GetRenderer())
	{
		ISlateRHIRendererModule* Module = FModuleManager::LoadModulePtr<ISlateRHIRendererModule>(TEXT("SlateRHIRenderer"));
		if (!Module || !FSlateApplication::Get().InitializeRenderer(Module->CreateSlateRHIRenderer(), true))
		{
			UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Could not initialize off-screen Slate rendering."));
			return 2;
		}
	}

	const FString OutputDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("MenuRedesign_20261228"), TEXT("ActualPreview")));
	if (!IFileManager::Get().MakeDirectory(*OutputDir, true) && !IFileManager::Get().DirectoryExists(*OutputDir))
	{
		UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] Could not create project preview folder: %s"), *OutputDir);
		return 3;
	}

	// Fail rather than exporting a mock/fallback when the actual Camp texture is missing.
	TStrongObjectPtr<UTexture2D> Background(LoadObject<UTexture2D>(
		nullptr, TEXT("/Game/UI/Menu/T_MenuCampBackground.T_MenuCampBackground")));
	if (!Background.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("[MenuArtwork] The /Game/UI/Menu/T_MenuCampBackground texture is not imported."));
		return 4;
	}

	const FMenuArtworkView Views[] = {
		{ EStudyMenuPage::Main, true, FIntPoint(1920, 1080), TEXT("01_Main_1920x1080.png") },
		{ EStudyMenuPage::ModeSelect, true, FIntPoint(1920, 1080), TEXT("02_ModeSelect_1920x1080.png") },
		{ EStudyMenuPage::Multiplayer, true, FIntPoint(1920, 1080), TEXT("03_Multiplayer_1920x1080.png") },
		{ EStudyMenuPage::JoinGame, true, FIntPoint(1920, 1080), TEXT("04_JoinGame_1920x1080.png") },
		{ EStudyMenuPage::Settings, true, FIntPoint(1920, 1080), TEXT("05_Settings_1920x1080.png") },
		{ EStudyMenuPage::Help, true, FIntPoint(1920, 1080), TEXT("06_Help_1920x1080.png") },
		{ EStudyMenuPage::Main, true, FIntPoint(1280, 720), TEXT("07_Main_1280x720.png") },
		{ EStudyMenuPage::Settings, true, FIntPoint(1280, 720), TEXT("08_Settings_1280x720.png") },
		// These two images show just the overlay against transparency, not a running match.
		{ EStudyMenuPage::Settings, false, FIntPoint(1920, 1080), TEXT("09_PauseOverlay_ONLY_1920x1080.png") },
		{ EStudyMenuPage::ReturnConfirm, false, FIntPoint(1920, 1080), TEXT("10_ReturnConfirmOverlay_ONLY_1920x1080.png") },
		{ EStudyMenuPage::Main, true, FIntPoint(1440, 1080), TEXT("11_Main_1440x1080_4x3.png") },
		{ EStudyMenuPage::Settings, true, FIntPoint(1440, 1080), TEXT("12_Settings_1440x1080_4x3.png") },
		{ EStudyMenuPage::Main, true, FIntPoint(2560, 1080), TEXT("13_Main_2560x1080_Ultrawide.png") },
	};

	FWidgetRenderer* Renderer = new FWidgetRenderer(true);
	bool bAllRendered = true;
	for (const FMenuArtworkView& View : Views)
	{
		const bool bRendered = RenderMenuArtwork(*Renderer, View, OutputDir);
		bAllRendered = bAllRendered && bRendered;
	}
	BeginCleanup(Renderer);
	FlushRenderingCommands();

	UE_LOG(LogTemp, Display, TEXT("[MenuArtwork] %s. Editor-only visual export; no gameplay or runtime validation performed."),
		bAllRendered ? TEXT("COMPLETE") : TEXT("INCOMPLETE"));
	return bAllRendered ? 0 : 5;
}

#else

UStudyMenuPreviewCommandlet::UStudyMenuPreviewCommandlet() {}
int32 UStudyMenuPreviewCommandlet::Main(const FString&) { return 1; }

#endif
