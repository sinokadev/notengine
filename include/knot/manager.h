#pragma once

#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <knot/error.h>
#include <knot/resources.h>
#include <knot/camera.h>

namespace knot {
/** @brief Owns and indexes scene objects by their numeric IDs. */
class ObjectManager {
public:
    ObjectManager() = default;
    ~ObjectManager();

    /** @brief Adds an object and assigns an ID.
     *  @param newObject Object to manage; must not be null.
     *  @param id Explicit ID to assign, or -1 for automatic assignment.
     *  @return The object's ID, InvalidArgument for invalid input, or AlreadyExists for a duplicate explicit ID. */
    Result<unsigned int> registerObject(std::shared_ptr<Object> newObject, int id = -1);

    /** @brief Adds an object, assigns it to a group, and assigns an ID.
     *  @param newObject Object to manage; must not be null.
     *  @param group Group name to assign to the object.
     *  @param id Explicit ID to assign, or -1 for automatic assignment.
     *  @return The object's ID, InvalidArgument for invalid input, or AlreadyExists for a duplicate explicit ID. */
    Result<unsigned int> registerObject(std::shared_ptr<Object> newObject, const std::string& group, int id = -1);

    /** @brief Sets the group for an object by ID.
     *  @return true when the object was found and updated. */
    bool setObjectGroup(unsigned int id, const std::string& group);

    /** @brief Adds an object to a group by ID.
     *  @return true when the object was found and updated. */
    bool addToGroup(const std::string& group, unsigned int id);

    /** @brief Removes the object with @p id.
     *  @return true when an object was removed. */
    bool removeObject(unsigned int id);

    /** @brief Finds a managed object.
     *  @return The object, or nullptr if no object has @p id. */
    Object* getObject(unsigned int id);
    /** @brief Finds a managed object (const overload).
     *  @return The object, or nullptr if no object has @p id. */
    const Object* getObject(unsigned int id) const;

    /** @brief Returns all managed objects belonging to @p group. */
    std::vector<Object*> getObjectsByGroup(const std::string& group) const;

    /** @brief Returns all managed objects belonging to @p group as shared pointers. */
    std::vector<std::shared_ptr<Object>> getSharedObjectsByGroup(const std::string& group) const;

    /** @brief Returns all managed objects belonging to @p group. Alias for getObjectsByGroup(). */
    std::vector<Object*> getGroup(const std::string& group) const {
        return getObjectsByGroup(group);
    }

    /** @brief Returns all managed objects belonging to @p group. Overload of getObjects(). */
    std::vector<Object*> getObjects(const std::string& group) const {
        return getObjectsByGroup(group);
    }

    /** @brief Returns all managed objects belonging to @p group as shared pointers. Alias for getSharedObjectsByGroup(). */
    std::vector<std::shared_ptr<Object>> getSharedGroup(const std::string& group) const {
        return getSharedObjectsByGroup(group);
    }

    /** @brief Returns all unique group names among managed objects. */
    std::vector<std::string> getGroups() const;

    /** @brief Applies a world-space delta to a group as one compound object.
     *  Rotation and scale act around delta.pivot (a world-space point).
     *  Calls accumulate in order; each current member is transformed once,
     *  including objects with multiple group tags. Local object TRS is preserved.
     *  New members do not inherit earlier calls. No scene hierarchy is created.
     *  @return Number of transformed objects; zero for an empty/unknown group. */
    size_t transformGroup(const std::string& group, const Transform& delta);

    /** @brief Removes every managed object and resets ID allocation. */
    void clear();
    /** @brief Releases all managed objects. Equivalent to clear(). */
    void shutdown();

    /** @brief Returns the managed objects in registration order. */
    const std::list<std::shared_ptr<Object>>& getObjects() const {
        return objects;
    }

private:
    unsigned int allocateId();

    std::list<std::shared_ptr<Object>> objects;
    std::unordered_map<unsigned int, std::list<std::shared_ptr<Object>>::iterator> idToIterator;

    unsigned int nextId = 1;
};

/** @brief Owns and indexes scene lights by their numeric IDs. */
class LightManager {
public:
    LightManager() = default;
    ~LightManager();

    /** @brief Adds a light and assigns an ID when it has none.
     *  @return The light's ID, or an error. */
    Result<unsigned int> registerLight(std::shared_ptr<Light> newLight);

    /** @brief Removes the light with @p id.
     *  @return true when a light was removed. */
    bool removeLight(unsigned int id);

    /** @brief Finds a managed light, or nullptr when absent. */
    Light* getLight(unsigned int id);
    /** @brief Returns all managed directional lights. */
    std::vector<const DirLight*> getDirLights() const;
    /** @brief Returns all managed PBR point lights. */
    std::vector<const PbrPointLight*> getPointLights() const;

    /** @brief Removes every managed light and resets ID allocation. */
    void clear();
    /** @brief Releases all managed lights. Equivalent to clear(). */
    void shutdown();

    /** @brief Returns the managed lights in registration order. */
    const std::list<std::shared_ptr<Light>>& getLights() const {
        return lights;
    }

private:
    std::list<std::shared_ptr<Light>> lights;
    std::unordered_map<unsigned int, std::list<std::shared_ptr<Light>>::iterator> idToIterator;

    unsigned int nextId = 1;
};

/** @brief Owns user and engine-internal shader programs. */
class ShaderManager {
public:
    /** @brief Returns the process-wide shader manager. */
    static ShaderManager& get();

    ~ShaderManager();

    ShaderManager(const ShaderManager&) = delete;
    ShaderManager& operator=(const ShaderManager&) = delete;
    ShaderManager(ShaderManager&&) = delete;
    ShaderManager& operator=(ShaderManager&&) = delete;

    /** @brief Creates the built-in alpha, PBR, and particle shaders.
     *  @return Success or an initialization error. */
    VoidResult init();
    /** @brief Releases user shaders while retaining engine-internal shaders. */
    void clear();
    /** @brief Releases all shader resources, including engine-internal shaders. */
    void shutdown();

    /** @brief Compiles and registers a named user shader program.
     *  @param ss Source files for the vertex and fragment stages.
     *  @param name Lookup name for the new shader.
     *  @return The compiled shader, or an error. */
    Result<std::shared_ptr<Shader>> createShader(std::shared_ptr<ShaderSource> ss, const std::string& name);

    /** @brief Compiles and registers a protected engine-internal shader program.
     *  Repeated calls with an existing internal name return its registered shader. */
    Result<std::shared_ptr<Shader>> createInternalShader(std::shared_ptr<ShaderSource> ss, const std::string& name);

    /** @brief Removes a user shader.
     *  @return true when the shader existed and was removable. */
    bool removeShader(unsigned int id);

    /** @brief Finds a shader by its numeric ID. */
    std::shared_ptr<Shader> getShader(unsigned int id);
    /** @brief Finds a shader by its registered name. */
    std::shared_ptr<Shader> getShader(const std::string& name);

    /** @brief Returns the managed shaders in creation order. */
    const std::list<std::shared_ptr<Shader>>& getShaders() const {
        return shaders;
    }

private:
    ShaderManager() = default;
    Result<std::shared_ptr<Shader>> createShaderImpl(std::shared_ptr<ShaderSource> ss, const std::string& name, bool isInternal);

    std::list<std::shared_ptr<Shader>> shaders;
    std::unordered_set<unsigned int> internalShaderIds;
    std::unordered_map<unsigned int, std::list<std::shared_ptr<Shader>>::iterator> idToIterator;
    std::unordered_map<std::string, unsigned int> nameToId;

    unsigned int nextId = 1;
};
} // namespace knot
