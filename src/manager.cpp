#include <knot/manager.h>

#include <utility>

namespace knot {

unsigned int ObjectManager::allocateId() {
    while (nextId == 0 || idToIterator.find(nextId) != idToIterator.end()) {
        nextId++;
    }
    return nextId++;
}

Result<unsigned int> ObjectManager::registerObject(std::shared_ptr<Object> newObject, int id) {
    if (!newObject) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot register a null object"));
    }

    if (id == -1 && newObject->id != 0) {
        auto existing = idToIterator.find(newObject->id);
        if (existing != idToIterator.end() && *existing->second == newObject) {
            return std::unexpected(make_error(ErrorCode::AlreadyExists, "Object is already registered: " + std::to_string(newObject->id)));
        }
    }

    unsigned int finalId = 0;
    if (id == -1) {
        finalId = allocateId();
    } else {
        if (id < 0) {
            return std::unexpected(make_error(ErrorCode::InvalidArgument, "Object ID must be -1 or non-negative"));
        }
        const unsigned int requestedId = static_cast<unsigned int>(id);
        if (idToIterator.find(requestedId) != idToIterator.end()) {
            return std::unexpected(make_error(ErrorCode::AlreadyExists, "Object ID is already registered: " + std::to_string(requestedId)));
        }
        finalId = requestedId;
    }

    newObject->id = finalId;
    objects.push_back(newObject);
    auto it = --objects.end();
    idToIterator[finalId] = it;

    return finalId;
}
bool ObjectManager::removeObject(unsigned int id) {
    auto it = idToIterator.find(id);
    if (it == idToIterator.end()) {
        return false;
    }

    objects.erase(it->second);
    idToIterator.erase(it);
    return true;
}

ObjectManager::~ObjectManager() {
    shutdown();
}

void ObjectManager::clear() {
    objects.clear();
    idToIterator.clear();
    nextId = 1;
}

void ObjectManager::shutdown() {
    clear();
}

Object* ObjectManager::getObject(unsigned int id) {
    auto it = idToIterator.find(id);
    if (it != idToIterator.end()) {
        return it->second->get();
    }

    return nullptr;
}

const Object* ObjectManager::getObject(unsigned int id) const {
    auto it = idToIterator.find(id);
    if (it != idToIterator.end()) {
        return it->second->get();
    }

    return nullptr;
}

Result<unsigned int> ObjectManager::registerObject(std::shared_ptr<Object> newObject, const std::string& group, int id) {
    if (!newObject) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot register a null object"));
    }

    auto result = registerObject(newObject, id);
    if (result && !group.empty()) {
        newObject->setGroup(group);
    }
    return result;
}

bool ObjectManager::setObjectGroup(unsigned int id, const std::string& group) {
    Object* obj = getObject(id);
    if (!obj) {
        return false;
    }
    obj->setGroup(group);
    return true;
}

bool ObjectManager::addToGroup(const std::string& group, unsigned int id) {
    Object* obj = getObject(id);
    if (!obj) {
        return false;
    }
    obj->addGroup(group);
    return true;
}

std::vector<Object*> ObjectManager::getObjectsByGroup(const std::string& group) const {
    std::vector<Object*> result;
    if (group.empty()) {
        return result;
    }

    for (const auto& obj : objects) {
        if (obj && obj->isInGroup(group)) {
            result.push_back(obj.get());
        }
    }

    return result;
}

std::vector<std::shared_ptr<Object>> ObjectManager::getSharedObjectsByGroup(const std::string& group) const {
    std::vector<std::shared_ptr<Object>> result;
    if (group.empty()) {
        return result;
    }

    for (const auto& obj : objects) {
        if (obj && obj->isInGroup(group)) {
            result.push_back(obj);
        }
    }

    return result;
}

std::vector<std::string> ObjectManager::getGroups() const {
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;

    for (const auto& obj : objects) {
        if (!obj) {
            continue;
        }
        for (const auto& g : obj->groups) {
            if (!g.empty() && seen.insert(g).second) {
                result.push_back(g);
            }
        }
    }

    return result;
}

size_t ObjectManager::transformGroup(const std::string& group, const Transform& delta) {
    const glm::mat4 matrix = delta.getWorldMatrix();
    auto members = getObjectsByGroup(group);
    for (auto* object : members) {
        object->groupTransform = matrix * object->groupTransform;
        object->groupTransformDirty = true;
    }
    return members.size();
}

LightManager::~LightManager() {
    shutdown();
}

Result<unsigned int> LightManager::registerLight(std::shared_ptr<Light> newLight) {
    if (!newLight) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Cannot register a null light"));
    }

    if (newLight->id == 0) {
        while (nextId == 0 || idToIterator.find(nextId) != idToIterator.end()) {
            ++nextId;
        }
        newLight->id = nextId++;
    } else if (idToIterator.find(newLight->id) != idToIterator.end()) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Light ID is already registered: " + std::to_string(newLight->id)));
    }

    lights.push_back(newLight);
    auto it = --lights.end();
    idToIterator[newLight->id] = it;

    return newLight->id;
}

bool LightManager::removeLight(unsigned int id) {
    auto it = idToIterator.find(id);

    if (it == idToIterator.end()) {
        return false;
    }

    lights.erase(it->second);
    idToIterator.erase(it);

    return true;
}

void LightManager::clear() {
    lights.clear();
    idToIterator.clear();
    nextId = 1;
}

void LightManager::shutdown() {
    clear();
}

Light* LightManager::getLight(unsigned int id) {
    auto it = idToIterator.find(id);

    if (it != idToIterator.end()) {
        return it->second->get();
    }

    return nullptr;
}

std::vector<const DirLight*> LightManager::getDirLights() const {
    std::vector<const DirLight*> result;

    for (const auto& light : lights) {
        if (const auto* dirLight = dynamic_cast<const DirLight*>(light.get())) {
            result.push_back(dirLight);
        }
    }

    return result;
}

std::vector<const PbrPointLight*> LightManager::getPointLights() const {
    std::vector<const PbrPointLight*> result;

    for (const auto& light : lights) {
        if (const auto* pointLight = dynamic_cast<const PbrPointLight*>(light.get())) {
            result.push_back(pointLight);
        }
    }

    return result;
}

ShaderManager& ShaderManager::get() {
    static ShaderManager instance;
    return instance;
}

ShaderManager::~ShaderManager() {
    shutdown();
}

void ShaderManager::clear() {
    for (auto it = shaders.begin(); it != shaders.end();) {
        const unsigned int id = (*it)->getId();
        if (internalShaderIds.find(id) != internalShaderIds.end()) {
            ++it;
            continue;
        }

        idToIterator.erase(id);
        for (auto nameIt = nameToId.begin(); nameIt != nameToId.end();) {
            if (nameIt->second == id) {
                nameIt = nameToId.erase(nameIt);
            } else {
                ++nameIt;
            }
        }
        it = shaders.erase(it);
    }
}

void ShaderManager::shutdown() {
    shaders.clear();
    internalShaderIds.clear();
    idToIterator.clear();
    nameToId.clear();
    nextId = 1;
}

VoidResult ShaderManager::init() {
    if (getShader("alphaShader") && getShader("pbrShader") && getShader("particleShader")) {
        return {};
    }

    auto alphaSource = std::make_shared<ShaderSource>(AlphaShader::GetSource());
    if (!alphaSource->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load default alpha shader sources"));
    }

    auto alphaShader = createInternalShader(alphaSource, "alphaShader");
    if (!alphaShader) {
        return std::unexpected(alphaShader.error());
    }

    auto pbrSource = std::make_shared<ShaderSource>(PbrShader::GetSource());
    if (!pbrSource->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load default pbr shader sources"));
    }

    auto pbrShader = createInternalShader(pbrSource, "pbrShader");
    if (!pbrShader) {
        return std::unexpected(pbrShader.error());
    }

    auto particleSource = std::make_shared<ShaderSource>(ParticleShader::GetSource());
    if (!particleSource->isValid()) {
        return std::unexpected(make_error(ErrorCode::ResourceLoadFailed, "Failed to load default particle shader sources"));
    }

    auto particleShader = createInternalShader(particleSource, "particleShader");
    if (!particleShader) {
        return std::unexpected(particleShader.error());
    }

    return {};
}

Result<std::shared_ptr<Shader>> ShaderManager::createShader(std::shared_ptr<ShaderSource> ss, const std::string& name) {
    return createShaderImpl(std::move(ss), name, false);
}

Result<std::shared_ptr<Shader>> ShaderManager::createInternalShader(std::shared_ptr<ShaderSource> ss, const std::string& name) {
    const auto existing = nameToId.find(name);
    if (existing != nameToId.end()) {
        if (internalShaderIds.find(existing->second) != internalShaderIds.end()) {
            return getShader(existing->second);
        }
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Shader name is already registered: '" + name + "'"));
    }
    return createShaderImpl(std::move(ss), name, true);
}

Result<std::shared_ptr<Shader>> ShaderManager::createShaderImpl(std::shared_ptr<ShaderSource> ss, const std::string& name, bool isInternal) {
    if (!ss || !ss->isValid()) {
        return std::unexpected(make_error(ErrorCode::InvalidArgument, "Invalid shader source for '" + name + "'"));
    }

    if (nameToId.find(name) != nameToId.end()) {
        return std::unexpected(make_error(ErrorCode::AlreadyExists, "Shader name is already registered: '" + name + "'"));
    }

    const unsigned int newId = nextId++;
    auto shader = std::make_shared<Shader>(ss, newId);
    if (!shader->isValid()) {
        std::string message = "Shader creation failed for '" + name + "'";
        if (!shader->getErrorLog().empty()) {
            message += ": " + shader->getErrorLog();
        }
        return std::unexpected(make_error(ErrorCode::ShaderCompileFailed, std::move(message)));
    }

    shaders.push_back(shader);

    auto it = --shaders.end();
    idToIterator[newId] = it;
    nameToId[name] = newId;
    if (isInternal) {
        internalShaderIds.insert(newId);
    }

    return shader;
}

bool ShaderManager::removeShader(unsigned int id) {
    if (internalShaderIds.find(id) != internalShaderIds.end()) {
        return false;
    }

    auto it = idToIterator.find(id);
    if (it == idToIterator.end()) {
        return false;
    }

    shaders.erase(it->second);
    idToIterator.erase(it);

    for (auto nameIt = nameToId.begin(); nameIt != nameToId.end();) {
        if (nameIt->second == id) {
            nameIt = nameToId.erase(nameIt);
        } else {
            ++nameIt;
        }
    }

    return true;
}

std::shared_ptr<Shader> ShaderManager::getShader(unsigned int id) {
    auto it = idToIterator.find(id);
    if (it != idToIterator.end()) {
        return *it->second;
    }

    return nullptr;
}

std::shared_ptr<Shader> ShaderManager::getShader(const std::string& name) {
    auto it = nameToId.find(name);
    if (it != nameToId.end()) {
        return getShader(it->second);
    }

    return nullptr;
}

} // namespace knot
