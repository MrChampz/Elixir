#pragma once

#include <Engine/Core/UUID.h>
#include <Engine/Core/CoreTypes.h>
#include <Engine/Core/Color.h>
#include <Engine/Core/Timer.h>
#include <Engine/Core/Malloc.h>
#include <Engine/Core/Memory.h>
#include <Engine/Core/Buffer.h>
#include <Engine/Core/DeletionQueue.h>
#include <Engine/Core/ValidationFlag.h>
#include <Engine/Core/Application.h>
#include <Engine/Core/FrameProfiler.h>
#include <Engine/Core/Window.h>
#include <Engine/Core/Platform.h>
#include <Engine/Core/Executor/Executor.h>
#include <Engine/Core/Executor/WaitGroup.h>

#include <Engine/Event/Event.h>
#include <Engine/Event/ApplicationEvent.h>
#include <Engine/Event/WindowEvent.h>
#include <Engine/Event/KeyEvent.h>
#include <Engine/Event/MouseEvent.h>
#include <Engine/Event/EventFormatter.h>

#include <Engine/Logging/Log.h>

#include <Engine/Input/Input.h>
#include <Engine/Input/InputManager.h>
#include <Engine/Input/InputCodes.h>

#include <Engine/Camera/OrthographicCamera.h>
#include <Engine/Camera/PerspectiveCamera.h>
#include <Engine/Camera/OrthographicCameraController.h>
#include <Engine/Camera/PerspectiveCameraController.h>
#include <Engine/Camera/ArcBallCameraController.h>
#include <Engine/Camera/SplineCameraController.h>

#include <Engine/Graphics/GraphicsTypes.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/FrameSlotState.h>
#include <Engine/Graphics/DeferredReleaseQueue.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Memory.h>
#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Sampler.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Graphics/ImageSet.h>
#include <Engine/Graphics/TextureLoader.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Graphics/RenderableSnapshot.h>

#include <Engine/Renderer/Frustum.h>
#include <Engine/Renderer/Scene.h>
#include <Engine/Renderer/SceneView.h>
#include <Engine/Renderer/SceneRenderer.h>

#include <Engine/Font/Font.h>
#include <Engine/Font/FontManager.h>
#include <Engine/Font/UTF8.h>

#include <Engine/GUI/Canvas.h>
#include <Engine/GUI/HorizontalBox.h>
#include <Engine/GUI/VerticalBox.h>
#include <Engine/GUI/Overlay.h>
#include <Engine/GUI/Button.h>
#include <Engine/GUI/TextBlock.h>

#include <Engine/Mesh/Mesh.h>
#include <Engine/Mesh/MeshLighting.h>
#include <Engine/Mesh/MeshLoader.h>
#include <Engine/Mesh/MeshLoaderRegistry.h>
#include <Engine/Mesh/StaticMesh.h>
#include <Engine/Mesh/StaticMeshRenderer.h>
#include <Engine/Mesh/SkeletalMesh.h>
#include <Engine/Mesh/SkeletalMeshInstance.h>
#include <Engine/Mesh/SkeletalMeshRenderer.h>

#include <Engine/Animation/BoneTransform.h>
#include <Engine/Animation/BoneMask.h>
#include <Engine/Animation/Skeleton.h>
#include <Engine/Animation/SkeletonSocket.h>
#include <Engine/Animation/Pose.h>
#include <Engine/Animation/PoseModifier.h>
#include <Engine/Animation/TwoBoneIK.h>
#include <Engine/Animation/Sequence.h>
#include <Engine/Animation/BlendSpace.h>
#include <Engine/Animation/BlendSpace1D.h>
#include <Engine/Animation/BlendSpace2D.h>
#include <Engine/Animation/StateMachine.h>
#include <Engine/Animation/AnimationMontage.h>
#include <Engine/Animation/AnimationLayer.h>
#include <Engine/Animation/AnimationPlayer.h>
#include <Engine/Animation/AnimationPlayback.h>
#include <Engine/Animation/SequenceNode.h>
#include <Engine/Animation/BlendSpaceNode.h>
#include <Engine/Animation/StateMachineNode.h>
#include <Engine/Animation/BlendNode.h>
#include <Engine/Animation/Animation.h>
#include <Engine/Animation/AnimationGraph.h>
#include <Engine/Animation/AnimationManager.h>

#include <Engine/Aether/System.h>
