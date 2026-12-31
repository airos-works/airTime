// Copyright 2026, air/OS contributors. Distributed under the MIT License.
#pragma once

#include <Button.h>
#include <LayoutBuilder.h>
#include <SceneView.h>
#include <StringView.h>
#include "FrameRenderer.h"
#include "VideoFrame.h"

namespace airtime {

// Keep a reference to the displayed picture. Decoding may advance or
// close the file while this window is inspecting a particular instant.
class PanoramaWindow final : public BWindow {
public:
	PanoramaWindow(VideoFramePtr frame, BRect owner)
		: BWindow(BRect(0,0,719,449), "360° frame", B_TITLED_WINDOW,
			B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE),
		fFrame(frame)
	{
		fView = new BScene3D::SceneView("Panorama");
		fHelp = new BStringView("Help", "Preparing frame…");
		fHelp->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
		fHelp->SetTruncation(B_TRUNCATE_END);
		BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
			.Add(fView, 1)
			.AddGroup(B_HORIZONTAL).SetInsets(B_USE_HALF_ITEM_INSETS)
				.Add(fHelp, 1)
				.Add(new BButton("reset", "Reset view", new BMessage('360r'))).End();
		CenterIn(owner);
		MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
		fView->MakeFocus();
		PostMessage('360p');
	}

	void MessageReceived(BMessage* message) override
	{
		if (message->what == '360p') {
			bool ok = Prepare();
			fFrame.reset();
			fHelp->SetText(ok ? "Drag to look around. Scroll to zoom."
				: "Could not convert this frame.");
		} else if (message->what == '360r')
			Reset();
		else
			BWindow::MessageReceived(message);
	}

private:
	void Reset()
	{
		auto& s = fView->Graph();
		s[s.camera].camera.fieldOfView = 1.35f;
		fView->SetOrbit({}, 0, 0, 0);
	}

	bool Prepare()
	{
		using namespace BScene3D;
		const AVFrame* frame = fFrame->frame;
		if (!frame || frame->width <= 0 || frame->height <= 0)
			return false;
		auto texture = std::make_shared<Texture>();
		texture->width = std::min(4096, frame->width);
		texture->height = std::min(2048, frame->height);
		texture->pixels.resize(texture->width * texture->height);
		FrameRenderer renderer;
		if (!renderer.Render(frame, (uint8*)texture->pixels.data(), texture->width*4,
				texture->width, texture->height))
			return false;
		Scene& s = fView->Graph();
		Node& globe = s[s.Add()];
		globe.mesh = Mesh::Sphere(10, 96);
		// Look outward from the origin. Put the middle of the image at
		// -Z and keep left and right as seen by an observer inside.
		globe.pose.rotation = Quaternion::Axis({0,1,0}, Pi);
		for (auto& v : globe.mesh->vertices)
			v.u = 1 - v.u;
		globe.material.texture = texture;
		globe.material.unlit = globe.material.doubleSided = true;
		Reset();
		return true;
	}

	BScene3D::SceneView* fView;
	BStringView* fHelp;
	VideoFramePtr fFrame;
};

} // namespace airtime
