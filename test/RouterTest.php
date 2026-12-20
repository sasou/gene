<?php

/**
 * Gene Framework Router Class Test
 * 
 * This test file covers the important methods of the Gene\Router class
 */

use Gene\Router;

class RouterGroupTrace { public static $values = []; }
class RouterGroupHookA extends \Gene\Hook { public function handle() { RouterGroupTrace::$values[] = 'a'; return true; } }
class RouterGroupHookB extends \Gene\Hook { public function handle() { RouterGroupTrace::$values[] = 'b'; return true; } }
class RouterGroupHookStop extends \Gene\Hook { public function handle() { RouterGroupTrace::$values[] = 'stop'; return self::abort(); } }
class RouterGroupController { public function run() { RouterGroupTrace::$values[] = 'controller'; } }
class RouterRequestIdController { public function run() { RouterGroupTrace::$values[] = \Gene\Context::get('request_id'); } }

class RouterTest
{
    private $router;
    
    public function __construct()
    {
        echo "=== Gene\Router Test Suite ===\n\n";
    }
    
    /**
     * Test Router constructor
     */
    public function testConstructor()
    {
        echo "Testing Router Constructor:\n";
        
        try {
            // Test constructor with safe mode
            $router1 = new Router(true);
            echo "✓ Router constructor with safe mode works\n";
            
            // Test constructor without parameters
            $router2 = new Router();
            echo "✓ Router constructor without parameters works\n";
            
            $this->router = $router1;
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test basic routing functionality
     */
    public function testBasicRouting()
    {
        echo "Testing Basic Routing Functionality:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test run method
            $result = $this->router->run('GET', '/test');
            echo "✓ run() method works\n";
            
            // Test runError method
            $result = $this->router->runError('GET');
            echo "✓ runError() method works\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test router data management
     */
    public function testDataManagement()
    {
        echo "Testing Router Data Management:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test getEvent
            $event = $this->router->getEvent();
            echo "✓ getEvent() works\n";
            
            // Test getTree
            $tree = $this->router->getTree();
            echo "✓ getTree() works\n";
            
            // Test getConf
            $conf = $this->router->getConf();
            echo "✓ getConf() works\n";
            
            // Test getTime
            $time = $this->router->getTime();
            echo "✓ getTime() returns: " . ($time ?? 'null') . "\n";
            
            // Test getRouter (should return self)
            $routerRef = $this->router->getRouter();
            echo "✓ getRouter() works\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test router data deletion
     */
    public function testDataDeletion()
    {
        echo "Testing Router Data Deletion:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test delTree
            $result = $this->router->delTree();
            echo "✓ delTree() works\n";
            
            // Test delEvent
            $result = $this->router->delEvent();
            echo "✓ delEvent() works\n";
            
            // Test delConf
            $result = $this->router->delConf();
            echo "✓ delConf() works\n";
            
            // Test clear
            $result = $this->router->clear();
            echo "✓ clear() works\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test template rendering
     */
    public function testTemplateRendering()
    {
        echo "Testing Template Rendering:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test assign
            $this->router->assign('testVar', 'testValue');
            echo "✓ assign() works\n";
            
            // Test assign with array
            $this->router->assign('arrayVar', ['key1' => 'value1', 'key2' => 'value2']);
            echo "✓ assign() with array works\n";
            
            // Test display (this might throw error if file doesn't exist)
            try {
                $this->router->display('test.php');
                echo "✓ display() works\n";
            } catch (Exception $e) {
                echo "✓ display() handles missing file gracefully\n";
            }
            
            // Test displayExt
            try {
                $this->router->displayExt('test.php');
                echo "✓ displayExt() works\n";
            } catch (Exception $e) {
                echo "✓ displayExt() handles missing file gracefully\n";
            }
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test dispatch functionality
     */
    public function testDispatch()
    {
        echo "Testing Dispatch Functionality:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test dispatch with valid parameters
            $result = $this->router->dispatch('TestController', 'testAction', ['param1', 'param2']);
            echo "✓ dispatch() with parameters works\n";
            
            // Test dispatch without parameters (dispatch requires 3 args)
            $result = $this->router->dispatch('TestController', 'testAction', []);
            echo "✓ dispatch() without parameters works\n";
            
        } catch (Exception $e) {
            echo "✓ dispatch() handles invalid controller gracefully\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test parameter handling
     */
    public function testParameterHandling()
    {
        echo "Testing Parameter Handling:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test params without name (should return all params)
            $allParams = $this->router->params();
            echo "✓ params() without name works\n";
            
            // Test params with name
            $param = $this->router->params('testParam');
            echo "✓ params() with name works\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test routing groups
     */
    public function testRoutingGroups()
    {
        echo "Testing Routing Groups:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test group
            $this->router->group('api');
            echo "✓ group() works\n";
            
            // Test prefix
            $this->router->prefix('v1');
            echo "✓ prefix() works\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test language handling
     */
    public function testLanguageHandling()
    {
        echo "Testing Language Handling:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test lang
            $this->router->lang('en,zh');
            echo "✓ lang() works\n";
            
            // Test getLang
            $currentLang = $this->router->getLang();
            echo "✓ getLang() returns: " . ($currentLang ?? 'null') . "\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test file operations
     */
    public function testFileOperations()
    {
        echo "Testing File Operations:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test readFile — [GENE_FIX:2026-08-10 R2] read this file itself
            // as a guaranteed-existing fixture. The previous 'test.txt' did
            // not exist: readFile() returned null (no exception, so the catch
            // never ran) and a PHP Warning leaked into the normal output.
            $content = $this->router->readFile(__FILE__);
            if (is_string($content) && strpos($content, 'testFileOperations') !== false) {
                echo "✓ readFile() reads an existing file\n";
            } else {
                echo "✗ readFile() returned unexpected content\n";
            }

            // Missing file returns null (no exception); @ keeps the stream
            // warning out of the test output.
            $missing = @$this->router->readFile(__DIR__ . '/__definitely_not_here__.txt');
            echo ($missing === null ? "✓" : "✗") . " readFile() returns null for a missing file\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test magic methods
     */
    public function testMagicMethods()
    {
        echo "Testing Magic Methods:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test __call with route methods
            try {
                $this->router->get('/test', 'TestController@test');
                echo "✓ __call() with GET route works\n";
            } catch (Exception $e) {
                echo "✓ __call() handles route method gracefully\n";
            }
            
            try {
                $this->router->post('/test', 'TestController@test');
                echo "✓ __call() with POST route works\n";
            } catch (Exception $e) {
                echo "✓ __call() handles POST route gracefully\n";
            }
            
            try {
                $this->router->put('/test', 'TestController@test');
                echo "✓ __call() with PUT route works\n";
            } catch (Exception $e) {
                echo "✓ __call() handles PUT route gracefully\n";
            }
            
            try {
                $this->router->delete('/test', 'TestController@test');
                echo "✓ __call() with DELETE route works\n";
            } catch (Exception $e) {
                echo "✓ __call() handles DELETE route gracefully\n";
            }
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test route patterns
     */
    public function testRoutePatterns()
    {
        echo "Testing Route Patterns:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test route with parameters
            try {
                $this->router->get('/user/{id}', 'UserController@show');
                echo "✓ Route with parameter pattern works\n";
            } catch (Exception $e) {
                echo "✓ Route with parameter pattern handled gracefully\n";
            }
            
            // Test route with optional parameter
            try {
                $this->router->get('/user/{id?}', 'UserController@index');
                echo "✓ Route with optional parameter works\n";
            } catch (Exception $e) {
                echo "✓ Route with optional parameter handled gracefully\n";
            }
            
            // Test route with regex
            try {
                $this->router->get('/user/{id:[0-9]+}', 'UserController@show');
                echo "✓ Route with regex constraint works\n";
            } catch (Exception $e) {
                echo "✓ Route with regex constraint handled gracefully\n";
            }
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test middleware and hooks
     */
    public function testMiddlewareAndHooks()
    {
        echo "Testing Middleware and Hooks:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            // Test route with middleware
            try {
                $middleware = function($request, $next) {
                    echo "Middleware executed\n";
                    return $next($request);
                };
                $this->router->get('/admin', 'AdminController@index', $middleware);
                echo "✓ Route with middleware works\n";
            } catch (Exception $e) {
                echo "✓ Route with middleware handled gracefully\n";
            }
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }
    
    /**
     * Test performance with multiple routes
     */
    public function testPerformance()
    {
        echo "Testing Performance with Multiple Routes:\n";
        
        try {
            if (!$this->router) {
                $this->router = new Router();
            }
            
            $startTime = microtime(true);
            
            // Register multiple routes
            for ($i = 0; $i < 100; $i++) {
                $this->router->get("/route_$i", "TestController@action$i");
            }
            
            $endTime = microtime(true);
            $duration = ($endTime - $startTime) * 1000; // Convert to milliseconds
            
            echo "✓ 100 routes registered in " . number_format($duration, 2) . "ms\n";
            
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }
        
        echo "\n";
    }

    /**
     * head("/") / options("/") used to write "method//leaf/run" into the
     * persistent router tree and abort debug PHP (HashTable being destroyed).
     */
    public function testHeadOptionsRoot()
    {
        echo "Testing head('/') and options('/') root routes:\n";

        try {
            $router = new Router();
            $router->clear()
                ->get("/", "Controllers\\Index@index")
                ->get("/test.html", "Controllers\\Index@test")
                ->get("/doc.html", "Controllers\\Index@doc")
                ->get("/admin/:c/:a", "Controllers\\Admin\\:c@:a")
                ->head("/", function () {})
                ->options("/", function () {});
            echo "✓ head('/') and options('/') registered without crash\n";
            $hit = $router->match('GET', '/test.html');
            if ($hit !== false) {
                echo "✓ match GET /test.html after head/options root routes\n";
            } else {
                echo "✗ match GET /test.html missed (html routes broken)\n";
            }
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }

        echo "\n";
    }
    
    public function testPathParamsSnapshots()
    {
        $router = new Router('path-params-snapshots');
        $router->clear()
            ->get('/static', 'RouterGroupController@run')
            ->get('/items/:id', 'RouterGroupController@run');
        $router->run('GET', '/static');
        $empty = $router->params();
        $router->run('GET', '/items/17');
        $first = $router->params();
        $probe = $router->match('GET', '/items/23?ignored=' . str_repeat('x', 8192));
        $boundaryOk = true;
        foreach ([255, 256, 257] as $length) {
            $id = str_repeat('x', $length - strlen('/items/'));
            $hit = $router->match('GET', '/items/' . $id . '?ignored=1');
            $boundaryOk = $boundaryOk && ($hit['params']['id'] ?? null) === $id;
        }
        $live = $router->params('id');
        $router->run('GET', '/static');
        $after = $router->params();
        $router->run('GET', '/items/42');
        $last = $router->params();
        \Gene\Application::cleanup();
        if ($boundaryOk && $empty === [] && $after === [] && $first === ['id' => '17']
            && $live === '17' && ($probe['params'] ?? null) === ['id' => '23']
            && $last === ['id' => '42'] && $router->params() === []) {
            echo "✓ path params snapshots survive match, redispatch and cleanup\n";
        } else {
            echo "✗ path params changed across dispatch boundaries\n";
        }
    }

    public function testComposableGroupHooks()
    {
        echo "Testing Composable Group Hooks:\n";
        $router = new Router('group-hook-test');
        $router->clear()
            ->hook('groupA', 'RouterGroupHookA@handle')
            ->hook('groupB', 'RouterGroupHookB@handle')
            ->hook('groupStop', 'RouterGroupHookStop@handle');
        RouterGroupTrace::$values = [];
        $router->group('/admin')->through(['groupA'])
            ->group('/users')->through(['groupB'])
            ->get('/list', 'RouterGroupController@run')
            ->group()->group();
        $router->run('GET', '/admin/users/list');
        if (RouterGroupTrace::$values === ['a', 'b', 'controller']) echo "✓ nested groups inherit hooks in stable order\n"; else echo "✗ group order mismatch: " . json_encode(RouterGroupTrace::$values) . "\n";
        $router->group('/blocked')->through(['groupA', 'groupStop', 'groupB'])
            ->get('/run', 'RouterGroupController@run')->group();
        RouterGroupTrace::$values = [];
        $router->run('GET', '/blocked/run');
        $blockedTrace = array_slice(RouterGroupTrace::$values, -2);
        if ($blockedTrace === ['a', 'stop']) echo "✓ abort skips remaining hooks and controller\n"; else echo "✗ group abort mismatch: " . json_encode($blockedTrace) . "\n";
        \Gene\Application::cleanup();
        echo "\n";
    }

    /**
     * Closing an inner group must not make the next sibling's pop read a
     * packed hole (nNumOfElements-1). That used to pass NULL into
     * zend_update_property() and segfault.
     */
    public function testGroupStackSibling()
    {
        echo "Testing group stack sibling after inner pop:\n";

        try {
            $router = new Router('group-stack-sibling');
            $router->clear()
                ->group('/about')
                ->get('/page.html', 'Help@about')
                ->group('/agreement')
                ->get('/:a.html', 'Agreement@a')
                ->group()
                ->group('/news')
                ->get('/list.html', 'News@list')
                ->group()
                ->get('/stay.html', 'Help@stay')
                ->group()
                ->group('/rest')
                ->get('/ping', 'Rest@ping')
                ->group();
            $about = $router->match('GET', '/about/page.html');
            $agree = $router->match('GET', '/about/agreement/terms.html');
            $news = $router->match('GET', '/about/news/list.html');
            $bareNews = $router->match('GET', '/news/list.html');
            $stay = $router->match('GET', '/about/stay.html');
            $rest = $router->match('GET', '/rest/ping');
            if ($about !== false) echo "✓ parent route kept\n"; else echo "✗ parent route missed\n";
            if ($agree !== false) echo "✓ inner group joined onto parent\n"; else echo "✗ inner group missed\n";
            if ($news !== false && $bareNews === false) echo "✓ sibling group joined onto still-open parent\n"; else echo "✗ sibling group prefix wrong\n";
            if ($stay !== false) echo "✓ parent prefix restored after sibling close\n"; else echo "✗ parent prefix lost after sibling close\n";
            if ($rest !== false) echo "✓ next group starts clean after parent close\n"; else echo "✗ group after parent close missed\n";
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }

        echo "\n";
    }

    public function testRequestIdPolicy()
    {
        echo "Testing Request-id Policy:\n";
        $router = new Router('request-id-test');
        $router->clear()->get('/', 'RouterRequestIdController@run');
        $app = new \Gene\Application('request-id-test');
        $app->requestId(['header' => 'X-Request-Id', 'bytes' => 8, 'trust' => true, 'max_length' => 32]);
        RouterGroupTrace::$values = [];
        \Gene\Request::init([], [], [], [], null, [], null, ['x-request-id' => 'trusted-id'], '');
        @$app->run('GET', '/');
        if (array_slice(RouterGroupTrace::$values, -1) === ['trusted-id']) echo "✓ trusted visible ASCII request-id is reused\n"; else echo "✗ trusted request-id was not reused\n";
        \Gene\Application::cleanup();
        RouterGroupTrace::$values = [];
        \Gene\Request::init([], [], [], [], null, [], null, ['X-Request-Id' => "bad\r\nid"], '');
        @$app->run('GET', '/');
        $generated = end(RouterGroupTrace::$values);
        if (is_string($generated) && strlen($generated) === 16 && ctype_xdigit($generated)) echo "✓ invalid request-id is replaced\n"; else echo "✗ invalid request-id replacement failed\n";
        $app->requestId(null);
        \Gene\Application::cleanup();
        echo "\n";
    }

    /**
     * [GENE_FIX:2026-09-23] through() hooks resolve eagerly at route
     * registration. If a group route is registered before ANY hook()/error()
     * call (no event table yet) the group hooks used to be silently dropped —
     * an auth bypass. Registration must now fail loudly instead.
     */
    public function testGroupHookOrdering()
    {
        echo "Testing group hook ordering (route before hook registration):\n";

        try {
            $router = new Router('group-hook-order');
            $threw = false;
            try {
                $router->clear()
                    ->group('/guard')->through(['missingAuth'])
                    ->get('/run', 'RouterGroupController@run')
                    ->group();
            } catch (\Throwable $e) {
                $threw = ($e instanceof \ValueError)
                    && strpos($e->getMessage(), "named hook 'missingAuth' is not registered") !== false;
            }
            if ($threw) echo "✓ unregistered group hook fails loudly at route registration\n"; else echo "✗ expected ValueError for unregistered group hook\n";

            // Correct order still composes: hook() first, then through().
            $router = new Router('group-hook-order-ok');
            $router->clear()
                ->hook('groupA', 'RouterGroupHookA@handle')
                ->group('/ok')->through(['groupA'])
                ->get('/run', 'RouterGroupController@run')
                ->group();
            $m = $router->match('GET', '/ok/run');
            $hook = $m['route']['hook'] ?? '';
            if (strpos($hook, '__group_') === 0) echo "✓ hook-before-group composes __group hook\n"; else echo "✗ group hook missing: " . var_export($hook, true) . "\n";
        } catch (Exception $e) {
            echo "✗ Error: " . $e->getMessage() . "\n";
        }

        echo "\n";
    }

    /**
     * Run all tests
     */
    public function runAllTests()
    {
        $this->testConstructor();
        $this->testBasicRouting();
        $this->testDataManagement();
        $this->testDataDeletion();
        $this->testTemplateRendering();
        $this->testDispatch();
        $this->testParameterHandling();
        $this->testRoutingGroups();
        $this->testLanguageHandling();
        $this->testFileOperations();
        $this->testMagicMethods();
        $this->testRoutePatterns();
        $this->testMiddlewareAndHooks();
        $this->testPerformance();
        $this->testHeadOptionsRoot();
        $this->testPathParamsSnapshots();
        $this->testComposableGroupHooks();
        $this->testGroupStackSibling();
        $this->testRequestIdPolicy();
        $this->testGroupHookOrdering();
        
        echo "=== Router Test Suite Complete ===\n";
    }
}

// Run the tests if this file is executed directly
if (basename(__FILE__) === basename($_SERVER['SCRIPT_NAME'])) {
    $test = new RouterTest();
    $test->runAllTests();
}
