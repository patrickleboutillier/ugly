{-# LANGUAGE ForeignFunctionInterface, OverloadedStrings, ScopedTypeVariables, TemplateHaskell #-}

-- | The Haskell binding's test (TAP): a Haskell program as the host, built
-- against the package 'ugly' (-dynamic -threaded, and -rdynamic so that
-- its own export module, below, is found in the process). Languages that
-- aren't built (UGLY_TEST_LANGS) are skipped.
module Main (main) where

import Control.Exception
import Control.Concurrent (forkIO, forkOS)
import Control.Concurrent.MVar
import Control.Monad (forM, forM_, unless)
import Data.IORef
import qualified Data.Map as M
import Foreign.C.Types (CInt (..))
import System.Environment (lookupEnv)
import System.Exit (exitFailure)
import System.IO

import qualified Ugly
import Ugly.Export (uglyModule)

-- The program's own module, for the other languages: "TestBinding".
double :: Int -> Int
double = (* 2)

greet :: String -> String
greet name = "hello, " ++ name

uglyModule "TestBinding" ['double, 'greet]


-- Haskell values the core holds a reference to (the plugin's count, for tests).
foreign import ccall safe "ugly_hs_live_refs" liveRefs :: IO CInt


data Tap = Tap (IORef Int) (IORef Bool)

ok :: Tap -> Bool -> String -> IO ()
ok (Tap n bad) good what = do
  i <- atomicModifyIORef' n (\k -> (k + 1, k + 1))
  putStrLn ((if good then "ok " else "not ok ") ++ show i ++ " - " ++ what)
  unless good (writeIORef bad True)

skip :: Tap -> String -> IO ()
skip (Tap n _) what = do
  i <- atomicModifyIORef' n (\k -> (k + 1, k + 1))
  putStrLn ("ok " ++ show i ++ " - " ++ what ++ " # SKIP")

-- | Whether an action throws an exception this predicate accepts.
throws :: Exception e => (e -> Bool) -> IO a -> IO Bool
throws p act = either p (const False) <$> try (act >> return ())

main :: IO ()
main = do
  hSetBuffering stdout LineBuffering
  langs <- maybe [] (words . map (\c -> if c == ',' then ' ' else c)) <$> lookupEnv "UGLY_TEST_LANGS"
  tap@(Tap n bad) <- Tap <$> newIORef 0 <*> newIORef False

  Ugly.withUgly $ do
    ok tap True "withUgly: the plugin registered, attached to this program's runtime"

    if "python" `notElem` langs then skip tap "python isn't built" else do
      json <- Ugly.module_ "python" "json"
      xs <- Ugly.invoke json "loads" ["[1, 2, 3]"]
      ok tap (xs == [1, 2, 3 :: Int]) "json.loads \"[1, 2, 3]\": a Python list, as a Haskell [Int] (the result by type)"
      s <- Ugly.invoke json "dumps" ["h\233llo"]
      ok tap (s == ("\"h\\u00e9llo\"" :: String)) "json.dumps \"h\233llo\": a string literal is a Value, a Python str"
      neg <- Ugly.invoke json "dumps" [-1.5]
      ok tap (neg == ("-1.5" :: String)) "json.dumps -1.5: a negative number literal is a Value"
      v <- Ugly.invoke json "loads" ["{\"a\": 1}"]
      ok tap (case v of Ugly.VForeign _ -> True; _ -> False) "json.loads to a Value: the raw result, a Python dict (VForeign)"
      case v of
        Ugly.VForeign d -> do
          l <- Ugly.language d
          t <- Ugly.traits d
          ok tap (l == "python" && "entries" `elem` t && "elements" `notElem` t)
            ("Ugly.language and Ugly.traits of a Python dict: " ++ l ++ " " ++ show t)
        _ -> ok tap False "Ugly.language and Ugly.traits of a Python dict"
      Ugly.invoke_ json "dumps" [1]
      ok tap True "invoke_: a call made for its effect, its result dropped"

      twice <- Ugly.eval "python" "lambda f, x: f(f(x))"
      r <- Ugly.callValue twice [Ugly.toValue ((+ 1) :: Int -> Int), 40]
      ok tap (r == (42 :: Int)) "Python calls back a Haskell function: f(f(40)), f = (+ 1)"

      caught <- throws (\(e :: Ugly.ForeignError) -> Ugly.errorLanguage e == "python" && Ugly.errorType e == "JSONDecodeError")
        (Ugly.invoke_ json "loads" ["{"])
      ok tap caught "json.loads \"{\": Python's JSONDecodeError, caught as a ForeignError"

      call0 <- Ugly.eval "python" "lambda f: f(0)"
      home <- throws (\(ErrorCall m) -> m == "zero")
        (Ugly.callValue_ call0 [Ugly.toValue ((\x -> if x == 0 then error "zero" else x) :: Int -> Int)])
      ok tap home "a Haskell error raised through Python comes home as itself (an ErrorCall)"

      -- Iteration (contract §2): a Python generator as a lazy Haskell list, and stepped by hand.
      gen <- Ugly.eval "python" "(x * x for x in __import__('itertools').count())"
      squares <- Ugly.toList gen
      ok tap (take 4 squares == [0, 1, 4, 9 :: Int]) "Ugly.toList: an infinite Python generator as a lazy [Int]"
      it <- Ugly.iter gen
      n1 <- Ugly.next it
      ok tap (n1 == Just (16 :: Int)) "Ugly.iter and Ugly.next: the same generator, from where the list left it"
      short <- Ugly.eval "python" "iter([1])"
      ends <- (,) <$> Ugly.next short <*> Ugly.next short
      ok tap (ends == (Just (1 :: Int), Nothing :: Maybe Int)) "  ... and Nothing at the end"
      failing <- Ugly.eval "python" "(1 / x for x in [1, 0])"
      xs' <- Ugly.toList failing
      errored <- throws (\(e :: Ugly.ForeignError) -> Ugly.errorType e == "ZeroDivisionError")
        (evaluate (sum (xs' :: [Double])))
      ok tap errored "a generator's error is thrown from the cell that ran into it"
      d <- Ugly.eval "python" "{'a': 1}"
      txt <- Ugly.toString d
      ok tap (txt == "{'a': 1}") "Ugly.toString: Python's str() of a dict"
      -- Entries (contract §2): a foreign keyed collection by key, and as a Map.
      dict <- Ugly.eval "python" "{'one': 1, 'two': 2, 3: 'three', 'keys': 4}"
      one <- Ugly.entry dict "one"
      three <- Ugly.entry dict 3
      none <- Ugly.entry dict "nope"
      ok tap (one == Just (1 :: Int) && three == Just ("three" :: String) && none == (Nothing :: Maybe Int))
        "Ugly.entry: a Python dict's entries by a string and by an int; Nothing for one that isn't there"
      Ugly.deleteEntry dict 3
      Ugly.deleteEntry dict 3
      Ugly.setEntry dict "five" 5
      count <- Ugly.entryCount dict
      ks <- Ugly.entryKeys dict
      shadowed <- Ugly.entry dict "keys"
      ok tap (count == 4 && ks == ["one", "two", "keys", "five" :: String] && shadowed == Just (4 :: Int))
        ("setEntry, deleteEntry (twice), entryCount, entryKeys; the key \"keys\" is an entry: " ++ show ks)
      (asMap :: M.Map String Int) <- Ugly.fromValue (Ugly.toValue dict)
      ok tap (M.toList asMap == [("five", 5), ("keys", 4), ("one", 1), ("two", 2 :: Int)])
        "a Python dict taken as a Map String Int"
      notMap <- throws (\(_ :: SomeException) -> True) (Ugly.eval "python" "[1, 2]" >>= \(m :: M.Map String Int) -> evaluate (M.size m))
      ok tap notMap "a value that isn't a keyed collection isn't a Map"
      look <- Ugly.eval "python" "lambda m: [m['b'], len(m), sorted(m.keys()), 'c' in m]"
      seen <- Ugly.callValue look [Ugly.toValue (M.fromList [("a", 1), ("b", 2 :: Int)] :: M.Map String Int)]
      seenText <- Ugly.toString (seen :: Ugly.Foreign)
      ok tap (seenText == "[2, 2, ['a', 'b'], False]") ("a Haskell Map in Python: m['b'], len(m), keys(), in: " ++ seenText)
      byInt <- Ugly.eval "python" "lambda m: m[2]"
      two <- Ugly.callValue byInt [Ugly.toValue (M.fromList [(1, "one"), (2, "two")] :: M.Map Int String)]
      ok tap (two == ("two" :: String)) "a Map Int String: its keys are ints"

      total <- Ugly.eval "python" "lambda xs: sum(xs)"
      s' <- Ugly.callValue total [Ugly.toValue [1 .. 4 :: Int]]
      ok tap (s' == (10 :: Int)) "Python's sum() over a Haskell list: its iteration"

      -- A program that only calls out: what it passed is released at its next call out.
      ignore <- Ugly.eval "python" "lambda f: None"
      held <- liveRefs
      forM_ [1 .. 100 :: Int] $ \i -> Ugly.callValue_ ignore [Ugly.toValue ((+ i) :: Int -> Int)]
      Ugly.callValue_ ignore [1]
      now <- liveRefs
      ok tap (now <= held + 1) ("100 functions passed to Python are released: " ++ show (now - held) ++ " still held")

      -- Unbound threads (forkIO) change OS thread between foreign calls: each call out
      -- must still run, start to end, on one thread and its ctx.
      dumps <- Ugly.get json "dumps"
      done <- newEmptyMVar
      calls <- maybe 20000 read <$> lookupEnv "UGLY_TEST_FORK_CALLS"
      forM_ [1 .. 4 :: Int] $ \t -> forkIO $ do
        outcome <- try (forM [1 .. calls :: Int] $ \i -> do
          text <- Ugly.callValue dumps [Ugly.toValue (t * 10000 + i)]
          return (text == show (t * 10000 + i)))
        putMVar done (either (\(e :: SomeException) -> Left (show e)) (Right . and) outcome)
      results <- mapM (const (takeMVar done)) [1 .. 4 :: Int]
      ok tap (all (== Right True) results) ("4 forkIO threads, " ++ show calls ++ " calls to Python each: " ++ show (filter (/= Right True) results))

      -- Python's truth of a Haskell list asks for its first element, not its length: [0..] has none.
      truth <- Ugly.eval "python" "lambda xs: [bool(xs[0]), bool(xs[1])]"
      bs <- Ugly.callValue truth [Ugly.toValue [[0 :: Int ..], []]]
      ok tap (bs == [True, False]) "bool() in Python of an infinite Haskell list, and of an empty one"

      own <- Ugly.eval "python" "__import__('ugly').module('haskell', 'TestBinding').double(21)"
      ok tap (own == (42 :: Int)) "Python uses this program's own export module (found in the process)"
      g <- Ugly.eval "python" "__import__('ugly').module('haskell', 'TestBinding').greet('python')"
      ok tap (g == ("hello, python" :: String)) "  ... greet(\"python\")"

    if "lua" `notElem` langs then skip tap "lua isn't built" else do
      str <- Ugly.module_ "lua" "string"
      cls <- Ugly.eval "lua" "local C = {} ; C.__index = C ; function C.new(x) return setmetatable({ x = x * 2 }, C) end ; return C"
      made <- Ugly.new cls [4]
      x <- Ugly.get made "x"
      ok tap (x == (8 :: Int)) "Ugly.new: an instance of a Lua class"
      u <- Ugly.invoke str "upper" ["abc"]
      ok tap (u == ("ABC" :: String)) "string.upper \"abc\": a Lua module from Haskell, on this thread"
      rep <- Ugly.invoke str "rep" ["ab", 3]
      ok tap (rep == ("ababab" :: String)) "string.rep \"ab\" 3: string and number literals as Values"
      ws <- Ugly.invoke str "gmatch" ["one two three", "%a+"] >>= Ugly.toList
      ok tap (ws == ["one", "two", "three" :: String]) "Ugly.toList over string.gmatch: a Lua iterator function"
      wrong <- throws (\(_ :: TypeError) -> True) (Ugly.invoke str "upper" ["abc"] >>= \(i :: Int) -> return i)
      ok tap wrong "a result that isn't the type asked for: a TypeError"
      _ <- Ugly.eval "lua" "shared_x = 42" :: IO Ugly.Value
      lg <- Ugly.globals "lua"
      sx <- Ugly.get lg "shared_x"
      ok tap (sx == (42 :: Int)) "Ugly.globals \"lua\": Lua's globals as members"

    Ugly.withUgly (ok tap True "withUgly nested: attached once")

  ok tap True "detached at the end of withUgly"

  -- withUgly on several threads at once: one attaches, and detaches once the others have ended.
  if "lua" `notElem` langs then skip tap "lua isn't built" else do
    doneW <- newEmptyMVar
    forM_ [1 .. 8 :: Int] $ \t -> forkOS $ do
      -- Each calls back into Haskell, for longer on each thread: one that ends early mustn't detach the others.
      r <- try (Ugly.withUgly (do
             sumOf <- Ugly.eval "lua" "function(f, n) local s = 0 ; for i = 1, n do s = s + f(i) end ; return s end"
             let k = t * 3000
             s <- Ugly.callValue sumOf [Ugly.toValue ((* 2) :: Int -> Int), Ugly.toValue k]
             return (s == k * (k + 1))))
      putMVar doneW (either (\(e :: SomeException) -> Left (show e)) Right r)
    rs <- mapM (const (takeMVar doneW)) [1 .. 8 :: Int]
    ok tap (all (== Right True) rs) ("withUgly on 8 threads at once: " ++ show (filter (/= Right True) rs))
    -- Detached for real (on the attaching thread, with its ctx): attaching again works.
    again <- try (Ugly.withUgly (Ugly.eval "lua" "1 + 1" :: IO Int))
    ok tap (either (\(e :: SomeException) -> Left (show e)) Right again == Right 2) ("withUgly again, after them: " ++ either (\(e :: SomeException) -> show e) show again)
  count <- readIORef n
  putStrLn ("1.." ++ show count)
  failed <- readIORef bad
  if failed then exitFailure else return ()
