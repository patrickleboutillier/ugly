{-# LANGUAGE TemplateHaskell #-}

-- | The relay's Haskell leg (relay.py): a composition of pure functions.
module Relay (make) where

import Data.List (intercalate)

import Ugly (Foreign)
import qualified Ugly
import Ugly.Export (uglyModule)


-- | make nextLeg is this leg: it changes the text and hands it on itself.
-- The Python leg arrives as a Haskell function, in IO: calling it runs it.
-- make with one argument is a partial application, which goes out callable.
make :: (String -> Foreign -> IO String) -> String -> Foreign -> IO String
make nextLeg s logList = do
  let t = (intercalate " / " . reverse . words) s
  Ugly.invoke_ logList "append" [Ugly.toValue ("intercalate \" / \" . reverse . words\t" ++ t)]
  nextLeg t logList

uglyModule "Relay" ['make]
