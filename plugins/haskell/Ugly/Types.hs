{-# LANGUAGE ExistentialQuantification #-}

-- | The types values cross as, both ways (Ugly.Value has the classes,
-- Ugly.Marshal the conversions to and from C).
module Ugly.Types
  ( Value (..), Box (..), Info (..), Members (..), Elems (..), Entries (..), Iteration (..), Arg (..), Conv
  , Want (..), Call (..), Refused (..), plainCall
  , Foreign (..), ForeignError (..), UglyException (..)
  , info, fixedMembers, fixedElems, fixedEntries
  ) where

import Control.Exception (Exception (..), evaluate)
import qualified Data.ByteString as B
import Data.Int
import Data.IORef (IORef)
import Data.String (IsString (..))
import qualified Data.Text as T
import Data.Typeable
import Foreign.ForeignPtr (ForeignPtr)
import Foreign.Ptr (Ptr)

import Ugly.Native (Err, Handle, Status)

-- | What crosses: a primitive, by value, a Haskell value in a box, or a
-- foreign value, by handle.
data Value
  = VNull
  | VBool !Bool
  | VInt !Int64
  | VDouble !Double
  | VString !T.Text
  | VBytes !B.ByteString
  | VBox !Box
  | VForeign !Foreign

-- | A string literal is a string Value (with OverloadedStrings): the
-- arguments of a call can be written ["[1, 2, 3]", 2].
instance IsString Value where
  fromString = VString . T.pack

-- | A number literal is an int or a double Value. The arithmetic is there
-- for literals (a negative one is negate 1): int with int stays an int,
-- with a double it's a double, and anything but a number is an error.
instance Num Value where
  fromInteger n
    | n >= toInteger (minBound :: Int64) && n <= toInteger (maxBound :: Int64) = VInt (fromInteger n)
    | otherwise = error ("ugly: the literal " ++ show n ++ " doesn't fit in an int")
  (+) = arith (+) (+)
  (-) = arith (-) (-)
  (*) = arith (*) (*)
  negate = unary negate negate
  abs = unary abs abs
  signum = unary signum signum

instance Fractional Value where
  fromRational = VDouble . fromRational
  a / b = VDouble (double a / double b)

arith :: (Int64 -> Int64 -> Int64) -> (Double -> Double -> Double) -> Value -> Value -> Value
arith i _ (VInt a) (VInt b) = VInt (i a b)
arith _ d a b = VDouble (d (double a) (double b))

unary :: (Int64 -> Int64) -> (Double -> Double) -> Value -> Value
unary i _ (VInt a) = VInt (i a)
unary _ d a = VDouble (d (double a))

double :: Value -> Double
double (VInt i) = fromIntegral i
double (VDouble d) = d
double _ = error "ugly: arithmetic on a Value that isn't a number"

-- | A Haskell value, its identity (the value itself), and what can be asked
-- of it. 'Typeable', so that it can be cast back when it comes home.
data Box = forall a. Typeable a => Box a Info

data Info = Info
  { infoType :: String              -- ^ describe's type name: "Note", "[Int]", "module"
  , infoShow :: Maybe (IO String)   -- ^ its text: ugly_to_string, and want = string (run when asked:
                                    --   a mutable value's text changes)
  , infoMembers :: Maybe Members    -- ^ MEMBERS
  , infoElems :: Maybe Elems        -- ^ ELEMENTS
  , infoCall :: Maybe (Call -> [Arg] -> Either Refused (Int, IO Value))   -- ^ CALLABLE: match, then run
  , infoMethods :: Maybe (String -> Maybe Value)   -- ^ for invoke: functions taking this value last
  , infoNew :: Bool                 -- ^ INSTANTIABLE: a constructor, which new calls
  , infoIter :: Maybe Iteration     -- ^ ITERABLE
  , infoEntries :: Maybe Entries    -- ^ ENTRIES
  }

-- | Iteration (contract §2): an iterable makes an iterator (a list does,
-- over its cells); an iterator steps, Nothing at the end. A step forces
-- only what it returns, so a lazy list is read as far as asked.
data Iteration = Iterable (IO Box) | Iterator (IO (Maybe Value))

-- | A box with nothing but a type name.
info :: String -> Info
info ty = Info ty Nothing Nothing Nothing Nothing Nothing False Nothing Nothing

-- | Members, read (and, for a mutable value, written) in IO.
data Members = Members
  { memberNames :: IO [String]
  , memberGet :: String -> IO (Maybe Value)
    -- | Nothing: immutable. Otherwise, for a name, how to set it from an
    -- argument (Nothing: no such member to set; its members are fixed).
  , memberSet :: Maybe (String -> Maybe (Arg -> Conv (IO ())))
  }

-- | An immutable value's members.
fixedMembers :: [String] -> (String -> Maybe Value) -> Members
fixedMembers names get = Members (return names) (return . get) Nothing

-- | Elements, read (and, for a mutable sequence, spliced) in IO.
data Elems = Elems
  { elemsLength :: IO Int
  , elemsIndex :: Int -> IO (Maybe Value)    -- ^ Nothing outside the elements
    -- | Nothing: immutable. Otherwise: from offset, remove n, insert these
    -- (the core has checked the range).
  , elemsSplice :: Maybe (Int -> Int -> [Arg] -> Conv (IO ()))
  }

-- | An immutable value's elements. The length is lazy, and forced only
-- when asked: an infinite list has none, but its elements can be read.
fixedElems :: Int -> (Int -> Maybe Value) -> Elems
fixedElems n at = Elems (evaluate n) (return . at) Nothing

-- | Entries (contract §2): a keyed collection's, by key, apart from its
-- members. A key is an argument, converted to the collection's key type; one
-- it can't hold isn't there.
data Entries = Entries
  { entriesCount :: IO Int
  , entriesKeys :: IO [Value]                  -- ^ in the collection's own order
  , entriesGet :: Arg -> IO (Maybe Value)      -- ^ Nothing: no such entry
    -- | Nothing: immutable. Otherwise, for a key: set it to a value, or
    -- delete it (Nothing; a key that isn't there is not an error).
  , entriesPut :: Maybe (Arg -> Maybe Arg -> Conv (IO ()))
  }

-- | An immutable collection's entries.
fixedEntries :: [Value] -> (Arg -> IO (Maybe Value)) -> Entries
fixedEntries keys get = Entries (evaluate (length keys)) (return keys) get Nothing

-- | An argument, as passed: a primitive, a Haskell value (a handle whose
-- home is this runtime, or a value already in Haskell), or a foreign
-- value. A foreign argument is borrowed: taking it (running the action)
-- makes a 'Foreign' of its own.
data Arg
  = ANull
  | ABool Bool
  | AInt Int64
  | ADouble Double
  | AString T.Text
  | ABytes B.ByteString
  | AHome Box
  | AForeign (IO Foreign)

-- | A conversion: why not, or its cost (0 is exact) and how. The "how" runs
-- only for the overload that's chosen.
type Conv a = Either String (Int, a)

-- | The kind the caller wants (ugly_kind).
data Want = WantAny | WantNull | WantBool | WantInt | WantDouble | WantString | WantBytes | WantHandle
  deriving (Eq, Show)

-- | What a call asks besides its arguments: the kind it wants back, which
-- ranks a polymorphic function's instantiations by their result, and the
-- hint, type arguments as TypeApplications gives them ("_" for any), which
-- picks among them.
data Call = Call
  { callWant :: Want
  , callHint :: Maybe [String]
  }

plainCall :: Call
plainCall = Call WantAny Nothing

-- | Why a call can't be made: its arguments (or the result wanted) don't
-- fit (UGLY_ERR_TYPE), or the hint names no instantiation (UGLY_ERR_NOT_FOUND).
data Refused = Refused String | NoInstance String

-- | A value from another language: an owned handle, released by a
-- finalizer once Haskell drops it (on a finalizer thread: the core defers
-- the release to the value's home thread).
data Foreign = Foreign
  { foreignHandle :: !Handle
  , foreignKeep :: !(ForeignPtr ())    -- ^ its finalizer releases the handle
  }

-- | A failure of an operation on a foreign value: a foreign exception, or
-- any other error (no such member, a stale handle), as the core reported
-- it. If it escapes Haskell, the original error goes on unchanged.
data ForeignError = ForeignError
  { errorStatus :: Status
  , errorLanguage :: String           -- ^ "python", "lua", "c", "core"...
  , errorType :: String               -- ^ in that language's terms: "ValueError"
  , errorMessage :: String
  , errorPayload :: Maybe Value       -- ^ the exception object, if any
  , errorOwned :: IORef (Ptr Err)     -- ^ the core's error, until it's restored or freed
  }

instance Show ForeignError where
  show e = errorLanguage e ++ " " ++ errorType e ++ ": " ++ errorMessage e

instance Exception ForeignError

-- | The root of exceptions that cross with their own members: a Haskell
-- exception type declared under it is raised to the core as a box of its
-- ToUgly instance (a ConformanceError's 'message'), still the same
-- SomeException, so that it comes home as itself. Ugly.Value's
-- 'uglyToException' and 'uglyFromException' declare one:
--
-- > instance Exception ConformanceError where
-- >   toException = uglyToException
-- >   fromException = uglyFromException
-- >   displayException = message
data UglyException = forall e. Exception e => UglyException e (Maybe Info)

instance Show UglyException where
  show (UglyException e _) = show e

instance Exception UglyException where
  displayException (UglyException e _) = displayException e
