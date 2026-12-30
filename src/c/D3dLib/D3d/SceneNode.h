////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Global/Vec.h"
#include "D3d/Renderer.h"

#include "D3d/MeshPrimitive.h"
#include "D3d/Material.h"

#include "Eigen/Eigen"

#include <vector>
#include <queue>

class GraphicObjectNode;

class SceneNode
{
protected:
	typedef std::map<int, GraphicObjectNode*> NodeRegistry;
	typedef Eigen::Matrix<size_t, GraphicObjectTypes::NumGO, 1> Histogram;

public:
	friend class RootSceneNode;
	friend class RenderFilter;

	SceneNode(GraphicObjectTypes type);

	virtual ~SceneNode();

	void update();

	virtual void attachToParentNode(SceneNode* parent);
	void detatchFromParentNode();

	// All transforms are column-vector matrices: localToWorld = parentToWorld * localToParent
	void setLocalToParent(const Eigen::Matrix4f& transform);
	Eigen::Matrix4f getLocalToWorldTransform() const;

	virtual bool isRenderable(){return false;}
	virtual SceneNode* pickNode(Vec<float> pnt, Vec<float> direction, GraphicObjectTypes filter, float& depthOut);

	int getIndex() const {return index;}
	const std::string& getLabel() const {return label;}
	void setLabel(const std::string& labelIn){label = labelIn;}

	SceneNode* getParentNode(){return parentNode;}

protected:
	SceneNode(int index, GraphicObjectTypes type);

	void setParentNode(SceneNode* parent);

	virtual NodeRegistry* getRegistry();
	virtual bool addEntries(NodeRegistry* registry);
	virtual bool removeEntries(NodeRegistry* registry);

	virtual bool addChildNode(SceneNode* child);
	virtual void detatchChildNode(SceneNode* child);

	virtual const std::vector<SceneNode*>& getChildren();
	virtual void updateTransforms(const Eigen::Matrix4f& parentToWorldIn);
	virtual void requestUpdate();

	void updateAddTypes();
	void updateSubtractTypes();

	virtual void addTypes(const Histogram& deltas);
	virtual void subtractTypes(const Histogram& deltas);

	Eigen::Matrix4f localToParentTransform;
	Eigen::Matrix4f parentToWorld;

	// Scene graph
	SceneNode* parentNode;
	std::vector<SceneNode*> childrenNodes;
	
	// Object properites
	int index;
	std::string label;

	// Type filter and child type listing
	Histogram childTypes;
	GraphicObjectTypes type;

	Vec<float> BoundingBox[2];
};


class GraphicObjectNode : public SceneNode
{
public:
	friend class Renderer;

	GraphicObjectNode(int index, GraphicObjectTypes type, std::shared_ptr<MeshPrimitive> mesh, std::shared_ptr<Material> material);
	virtual ~GraphicObjectNode();

	void releaseRenderResources();
	void setLightOn(bool on){material->getParams()->setLightOn(on);}

	void setColor(Vec<float> color, float alpha);
	void setRenderable(bool render);
	void setWireframe(bool wireframe);

	virtual bool isRenderable(){return renderable;}
	virtual SceneNode* pickNode(Vec<float> pnt, Vec<float> direction, GraphicObjectTypes filter, float& depthOut);

	const Eigen::Matrix4f& getLocalToWorld() const {return localToWorld;};

	std::shared_ptr<MeshPrimitive>& getMesh(){return mesh;}
	std::shared_ptr<Material>& getMaterial(){return material;}

protected:
	virtual bool addChildNode(SceneNode* child) { return false; }; //TODO: should probably be an error
	virtual void updateTransforms(const Eigen::Matrix4f& parentToWorldIn);

	virtual bool addEntries(NodeRegistry* registry);
	virtual bool removeEntries(NodeRegistry* registry);
private:
	GraphicObjectNode();

	// TODO: Should this be in the material?
	Eigen::Matrix4f localToWorld;

	bool renderable;

	// Render properties
	std::shared_ptr<MeshPrimitive> mesh;
	std::shared_ptr<Material> material;
};


class RenderFilter
{
public:
	RenderFilter(SceneNode* rootNode, GraphicObjectTypes filter);

	GraphicObjectNode* first();
	GraphicObjectNode* next();

private:
	SceneNode* getNext();
	bool checkFilter(SceneNode* node, GraphicObjectTypes filter);
	bool checkChildren(SceneNode* node, GraphicObjectTypes filter);

	SceneNode* root;
	GraphicObjectTypes filter;

	int checkIdx;
	std::queue<std::vector<SceneNode*>*> queue;
};


class RootSceneNode : public SceneNode
{
public:
	// ctx (optional, non-owning) receives error messages raised by the scene root
	explicit RootSceneNode(ViewerContext* ctx = nullptr);
	virtual ~RootSceneNode();

	virtual void attachToParentNode(SceneNode* parent){}

	void initRenderSectionNodes(Renderer::Section section, int numFrames);
	SceneNode* getRenderSectionNode(Renderer::Section section, int frame);

	int getNumFrames();

	std::map<int,GraphicObjectNode*>& sceneObjectRegistry(GraphicObjectTypes type);
	void removeRegisteredObjects(GraphicObjectTypes type);

	SceneNode* pickNode(Vec<float> pnt, Vec<float> direction, unsigned int currentFrame, GraphicObjectTypes filter,float& depthOut);
	virtual SceneNode* pickNode(Vec<float> pnt, Vec<float> direction, GraphicObjectTypes filter, float& depthOut){return NULL;}

	// Transform updates
	Eigen::Matrix4f getWorldRotation();

	void resetWorldTransform();
	void updateTranslation(Vec<float> origin);
	void updateRotation(const Eigen::Matrix4f& rotation);

protected:
	virtual bool addChildNode(SceneNode* child);
	void updateTransforms(const Eigen::Matrix4f& parentToWorldIn);

	void clearSectionNodes(Renderer::Section section);

	virtual NodeRegistry* getRegistry(){return registry;}

private:
	ViewerContext* context;

	Vec<float> origin;
	Eigen::Matrix4f rootRotationMatrix;

	NodeRegistry registry[GraphicObjectTypes::NumGO];

	std::vector<SceneNode*> rootChildrenNodes[Renderer::Section::SectionEnd];
};
