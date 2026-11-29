{-# LANGUAGE OverloadedStrings #-}
-- ghc -dynamic -threaded -package ugly Hello.hs && ./Hello: Haskell using Python.
import qualified Ugly

main :: IO ()
main = Ugly.withUgly $ do
  json <- Ugly.module_ "python" "json"
  xs <- Ugly.invoke json "loads" ["[1, 2, 3]"]
  print (sum (xs :: [Int]))                     -- 6: a Python list, as a [Int]
  twice <- Ugly.eval "python" "lambda f, x: f(f(x))"
  r <- Ugly.callValue twice [Ugly.toValue ((+ 1) :: Int -> Int), 40]
  print (r :: Int)                              -- 42: Python calls a Haskell function
