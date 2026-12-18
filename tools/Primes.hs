{-# LANGUAGE TemplateHaskell #-}

-- | A small Haskell library that comes with `ugly` and ugly-repl, to show
-- what Haskell brings to the others as a library: laziness. Its lists
-- have no end, and the language using them takes what it needs. Module
-- "Primes", in Primes.so.
module Primes () where

import Ugly.Export

-- | Every prime, by trial division by the primes before it.
primes :: [Integer]
primes = 2 : filter isPrime [3, 5 ..]

isPrime :: Integer -> Bool
isPrime n = n > 1 && all (\p -> n `mod` p /= 0) (takeWhile (\p -> p * p <= n) primes)

-- | The primes from n on.
primesFrom :: Integer -> [Integer]
primesFrom n = dropWhile (< n) primes

-- | Pairs of primes two apart: nobody knows whether this list ends.
twins :: [(Integer, Integer)]
twins = [(p, q) | (p, q) <- zip primes (drop 1 primes), q - p == 2]

-- | The Fibonacci numbers, each defined by the list itself.
fibs :: [Integer]
fibs = 0 : 1 : zipWith (+) fibs (drop 1 fibs)

uglyModule "Primes" ['primes, 'isPrime, 'primesFrom, 'twins, 'fibs]
