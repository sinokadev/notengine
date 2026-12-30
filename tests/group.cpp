// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 SinokaDev

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace
#include <glad/gl.h>
#include <GLFW/glfw3.h>
#include <knot/resources.h>
#include <knot/manager.h>
#include <knot/scene.h>
#include <knot/utility.h>

int main() {
    std::cout << "[INFO] Starting Object Group tests..." << std::endl;

    // 1. Basic Object Group API tests
    {
        auto obj = std::make_shared<knot::Object>();
        obj->setName("enemy_boss");
        require(obj->getName() == "enemy_boss", "Assertion failed: obj->getName() == \"enemy_boss\"");
        require(obj->hasNamePrefix("enemy"), "Assertion failed: obj->hasNamePrefix(\"enemy\")");
        require(!obj->hasNamePrefix("boss"), "Assertion failed: !obj->hasNamePrefix(\"boss\")");
        obj->setName("");
        require(obj->getName().empty(), "Assertion failed: obj->getName().empty()");
        require(obj->hasNamePrefix(""), "Assertion failed: obj->hasNamePrefix(\"\")");
        require(obj->groups.empty(), "Assertion failed: obj->groups.empty()");
        require(obj->getGroup() == nullptr, "Assertion failed: obj->getGroup() == nullptr");
        require(!obj->isInGroup("enemy"), "Assertion failed: !obj->isInGroup(\"enemy\")");

        obj->setGroup("enemy");
        require(obj->groups.front() == "enemy", "Assertion failed: obj->groups.front() == \"enemy\"");
        require(std::string(obj->getGroup()) == "enemy", "Assertion failed: std::string(obj->getGroup()) == \"enemy\"");
        require(obj->isInGroup("enemy"), "Assertion failed: obj->isInGroup(\"enemy\")");
        require(!obj->isInGroup("ally"), "Assertion failed: !obj->isInGroup(\"ally\")");

        // The first entry is the primary group.
        obj->groups[0] = "boss";
        require(std::string(obj->getGroup()) == "boss", "Assertion failed: std::string(obj->getGroup()) == \"boss\"");
        require(obj->isInGroup("boss"), "Assertion failed: obj->isInGroup(\"boss\")");

        // Multi-group support
        obj->addGroup("flying");
        require(obj->isInGroup("boss"), "Assertion failed: obj->isInGroup(\"boss\")");
        require(obj->isInGroup("flying"), "Assertion failed: obj->isInGroup(\"flying\")");
        require(!obj->isInGroup("ground"), "Assertion failed: !obj->isInGroup(\"ground\")");

        obj->removeGroup("boss");
        require(!obj->isInGroup("boss"), "Assertion failed: !obj->isInGroup(\"boss\")");
        require(obj->isInGroup("flying"), "Assertion failed: obj->isInGroup(\"flying\")");

        std::cout << "[PASS] Object group API tests passed." << std::endl;
    }

    // 2. ObjectManager Group API tests
    {
        knot::ObjectManager objManager;

        auto obj1 = std::make_shared<knot::Object>();
        obj1->setGroup("heroes");
        auto id1r = objManager.registerObject(obj1);
        if (!id1r) {
            std::cerr << "register failed\n";
            return 1;
        }
        unsigned int id1 = *id1r;

        auto obj2 = std::make_shared<knot::Object>();
        auto id2r = objManager.registerObject(obj2, "heroes");
        if (!id2r) {
            std::cerr << "register failed\n";
            return 1;
        }
        unsigned int id2 = *id2r;

        auto obj3 = std::make_shared<knot::Object>();
        auto id3r = objManager.registerObject(obj3, "monsters");
        if (!id3r) {
            std::cerr << "register failed\n";
            return 1;
        }
        unsigned int id3 = *id3r;

        auto obj4 = std::make_shared<knot::Object>();
        auto id4r = objManager.registerObject(obj4);
        if (!id4r) {
            std::cerr << "register failed\n";
            return 1;
        }
        unsigned int id4 = *id4r; // unassigned initially

        require(obj1->id == id1, "Assertion failed: obj1->id == id1");
        require(obj2->id == id2, "Assertion failed: obj2->id == id2");
        require(obj3->id == id3, "Assertion failed: obj3->id == id3");
        require(obj4->id == id4, "Assertion failed: obj4->id == id4");

        // Test getObjectsByGroup
        auto heroes = objManager.getObjectsByGroup("heroes");
        require(heroes.size() == 2, "Assertion failed: heroes.size() == 2");
        require(heroes[0] == obj1.get() || heroes[0] == obj2.get(), "Assertion failed: heroes[0] == obj1.get() || heroes[0] == obj2.get()");
        require(heroes[1] == obj1.get() || heroes[1] == obj2.get(), "Assertion failed: heroes[1] == obj1.get() || heroes[1] == obj2.get()");

        // Test getSharedObjectsByGroup
        auto sharedHeroes = objManager.getSharedObjectsByGroup("heroes");
        require(sharedHeroes.size() == 2, "Assertion failed: sharedHeroes.size() == 2");
        require(sharedHeroes[0] == obj1 || sharedHeroes[0] == obj2, "Assertion failed: sharedHeroes[0] == obj1 || sharedHeroes[0] == obj2");
        require(sharedHeroes[1] == obj1 || sharedHeroes[1] == obj2, "Assertion failed: sharedHeroes[1] == obj1 || sharedHeroes[1] == obj2");

        // Test aliases: getGroup, getObjects, getSharedGroup
        auto heroesAlias = objManager.getGroup("heroes");
        require(heroesAlias.size() == 2, "Assertion failed: heroesAlias.size() == 2");
        auto heroesOverload = objManager.getObjects("heroes");
        require(heroesOverload.size() == 2, "Assertion failed: heroesOverload.size() == 2");
        auto sharedHeroesAlias = objManager.getSharedGroup("heroes");
        require(sharedHeroesAlias.size() == 2, "Assertion failed: sharedHeroesAlias.size() == 2");

        // Test monsters group
        auto monsters = objManager.getObjectsByGroup("monsters");
        require(monsters.size() == 1, "Assertion failed: monsters.size() == 1");
        require(monsters[0] == obj3.get(), "Assertion failed: monsters[0] == obj3.get()");

        // Test non-existent group
        auto emptyGroup = objManager.getObjectsByGroup("nonexistent");
        require(emptyGroup.empty(), "Assertion failed: emptyGroup.empty()");

        // Test setObjectGroup on obj4
        bool setOk = objManager.setObjectGroup(id4, "monsters");
        require(setOk, "Assertion failed: setOk");
        monsters = objManager.getObjectsByGroup("monsters");
        require(monsters.size() == 2, "Assertion failed: monsters.size() == 2");

        // Test addToGroup on obj1
        bool addOk = objManager.addToGroup("flying", id1);
        require(addOk, "Assertion failed: addOk");
        auto flying = objManager.getObjectsByGroup("flying");
        require(flying.size() == 1, "Assertion failed: flying.size() == 1");
        require(flying[0] == obj1.get(), "Assertion failed: flying[0] == obj1.get()");

        // Test getGroups
        auto groups = objManager.getGroups();
        require(groups.size() >= 3, "Assertion failed: groups.size() >= 3"); // heroes, monsters, flying

        // Test mutation through returned pointers
        for (auto* hero : objManager.getObjectsByGroup("heroes")) {
            hero->position.y += 10.0f;
        }
        require(obj1->position.y == 10.0f, "Assertion failed: obj1->position.y == 10.0f");
        require(obj2->position.y == 10.0f, "Assertion failed: obj2->position.y == 10.0f");

        // Test removeObject updates group queries
        bool remOk = objManager.removeObject(id2);
        require(remOk, "Assertion failed: remOk");
        heroes = objManager.getObjectsByGroup("heroes");
        require(heroes.size() == 1, "Assertion failed: heroes.size() == 1");
        require(heroes[0] == obj1.get(), "Assertion failed: heroes[0] == obj1.get()");

        std::cout << "[PASS] ObjectManager group API tests passed." << std::endl;
    }

    // 3. Scene loading with group specification
    {
        if (!glfwInit()) {
            std::cerr << "Failed to init GLFW\n";
            return 1;
        }

        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

        GLFWwindow* window = glfwCreateWindow(640, 480, "Group Test", nullptr, nullptr);
        if (!window) {
            std::cerr << "Failed to create window\n";
            glfwTerminate();
            return 1;
        }

        glfwMakeContextCurrent(window);

        if (!gladLoadGL(glfwGetProcAddress)) {
            std::cerr << "Failed to init GLAD\n";
            glfwDestroyWindow(window);
            glfwTerminate();
            return 1;
        }

        int exitCode = 0;
        try {
            auto shaderInit = knot::ShaderManager::get().init();
            require(static_cast<bool>(shaderInit), "Default shader initialization failed");

            knot::Scene scene;
            const std::string scenePath = knot::getSourceRoot() + "assets/scene.seno";
            auto loadResult = scene.loadSeno(scenePath);
            if (!loadResult) {
                throw std::runtime_error("loadSeno failed: " + loadResult.error().message);
            }

            auto& om = scene.getObjectManager();

            // In assets/scene.seno, we set:
            // Object 100: "boxes"
            // Object 2: "boxes"
            // Object 3: "ground"
            auto boxes = om.getObjectsByGroup("boxes");
            require(boxes.size() == 2, "Assertion failed: boxes.size() == 2");

            auto ground = om.getObjectsByGroup("ground");
            require(ground.size() == 1, "Assertion failed: ground.size() == 1");

            // Check ID 100 is in boxes
            auto* obj100 = om.getObject(100);
            require(obj100 != nullptr, "Assertion failed: obj100 != nullptr");
            require(obj100->groups[0] == "boxes", "Assertion failed: obj100->groups[0] == \"boxes\"");
            require(obj100->isInGroup("boxes"), "Assertion failed: obj100->isInGroup(\"boxes\")");

            // Check ground object properties
            require(ground[0]->groups[0] == "ground", "Assertion failed: ground[0]->groups[0] == \"ground\"");
            require(ground[0]->scale.x == 200.0f, "Assertion failed: ground[0]->scale.x == 200.0f");

            // Seno v11 out-of-order parent linking (child declared before parent, by name and by ID)
            const std::string v11ParentPath = "/tmp/knot-v11-parent-test.seno";
            {
                std::ofstream out(v11ParentPath);
                out << R"({
                    "version": 11,
                    "meshes": [{
                        "type": "embedded",
                        "vertices": [
                            {"position": [0,0,0]}, {"position": [1,0,0]}, {"position": [0,1,0]}
                        ],
                        "indices": [0, 1, 2]
                    }],
                    "materials": [{ "shader": "pbrShader", "albedo": [1,1,1], "opacity": 0.5, "doubleSided": true, "aoStrength": 0.7 }],
                    "models": [{ "mesh": 0, "material": 0 }],
                    "objects": [
                        { "id": 1, "name": "childByName", "parent": "rootObj", "position": [1, 0, 0], "model": 0 },
                        { "id": 2, "name": "childById", "parent": 10, "position": [0, 2, 0], "model": 0 },
                        { "id": 3, "name": "orphan", "parent": "nonExistent", "position": [0, 0, 0], "model": 0 },
                        { "id": 10, "name": "rootObj", "position": [5, 0, 0], "model": 0 }
                    ]
                })";
            }
            knot::Scene v11Scene;
            auto v11Load = v11Scene.loadSeno(v11ParentPath);
            std::remove(v11ParentPath.c_str());
            if (!v11Load) {
                throw std::runtime_error("Seno v11 parent load failed: " + v11Load.error().message);
            }
            auto& v11Om = v11Scene.getObjectManager();
            auto* rootObj = v11Om.getObject(10);
            auto* childByName = v11Om.getObject(1);
            auto* childById = v11Om.getObject(2);
            auto* orphan = v11Om.getObject(3);
            require(rootObj && childByName && childById && orphan, "Seno v11 objects should all register");
            require(childByName->getParent().get() == rootObj, "childByName should link to rootObj declared later");
            require(childById->getParent().get() == rootObj, "childById should link to ID 10 declared later");
            require(orphan->getParent() == nullptr, "orphan with missing parent should remain root");
            require(std::abs(childByName->getWorldMatrix()[3][0] - 6.0f) < 1e-4f, "childByName world X should be 5 + 1 = 6");
            require(std::abs(childById->getWorldMatrix()[3][0] - 5.0f) < 1e-4f && std::abs(childById->getWorldMatrix()[3][1] - 2.0f) < 1e-4f,
                    "childById world pos should be (5, 2, 0)");
            auto pbrMat = std::dynamic_pointer_cast<knot::PbrMaterial>(rootObj->getMaterial());
            require(pbrMat && pbrMat->doubleSided && std::abs(pbrMat->getOpacity() - 0.5f) < 1e-4f && std::abs(pbrMat->aoStrength - 0.7f) < 1e-4f,
                    "Seno v11 extended PBR material properties mismatch");
        } catch (const std::exception& error) {
            std::cerr << "[FAIL] " << error.what() << '\n';
            exitCode = 1;
        }

        knot::ShaderManager::get().shutdown();
        glfwDestroyWindow(window);
        glfwTerminate();

        if (exitCode != 0) {
            return exitCode;
        }

        std::cout << "[PASS] Scene loadSeno with group tests passed." << std::endl;
    }

    std::cout << "[SUCCESS] All Object Group tests passed successfully!" << std::endl;
    return 0;
}
